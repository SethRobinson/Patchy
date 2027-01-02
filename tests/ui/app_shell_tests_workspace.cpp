#include <QClipboard>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QPointer>
#include <QUrl>
#include "ui/qt_paths.hpp"
#include "unicode_path_names.hpp"
#include "pdn_test_builder.hpp"
#include "local_psd_fixtures.hpp"
#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/blend_mode_ui.hpp"
#include <QScrollBar>
#include <QStatusBar>

#include "ui/canvas_brush_panel.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/command_search.hpp"
#include "ui/hotkey_registry.hpp"
#include "ui/recent_file_list.hpp"
#include "ui/desktop_only_feature.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/start_panel.hpp"
#include "ui/icon_theme.hpp"
#include "ui/app_settings.hpp"
#include "ui/build_info.hpp"
#include "ui/network_mounts.hpp"
#include "test_harness.hpp"
#include <patchy_version.hpp>
#include <QAbstractItemModel>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QCoreApplication>
#include <QScopeGuard>
#include <QSet>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QIODevice>
#include <QThread>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QWidgetAction>
#include <QAbstractButton>
#include <QTabBar>
#include <QLayout>
#include <QToolBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QPainter>
#include <QPixmap>
#include <QToolButton>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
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

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
using namespace patchy::test::ui::app_shell_support;

struct ToolPaletteOverflowSetup {
  QToolBar* palette{nullptr};
  QPushButton* foreground{nullptr};
  QPushButton* background{nullptr};
  QToolButton* quick_mask{nullptr};
  QToolButton* extension{nullptr};
  int fits_height{0};
};

// Looks up the tool palette widgets, verifies everything fits at a tall
// height, then shrinks the window to a ~40px palette shortage so the tail of
// the bottom cluster overflows into the extension button.
ToolPaletteOverflowSetup shrink_window_until_tool_palette_overflows(patchy::ui::MainWindow& window);

// A recent-folder pick opens the Open dialog on a later event-loop turn (after the menu
// closes), so a one-shot timer queued beside it can fire first and leave the modal
// waiting forever. This polls until the dialog is actually showing, then closes it, and
// returns the directory it opened in (empty when it never appeared).
QString answer_deferred_open_dialog(const std::function<void()>& trigger);

ToolPaletteOverflowSetup shrink_window_until_tool_palette_overflows(patchy::ui::MainWindow& window) {
  ToolPaletteOverflowSetup setup;
  setup.palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  CHECK(setup.palette != nullptr);
  setup.foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  setup.background = window.findChild<QPushButton*>(QStringLiteral("backgroundColorButton"));
  setup.quick_mask = window.findChild<QToolButton*>(QStringLiteral("quickMaskButton"));
  setup.extension = setup.palette->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
  CHECK(setup.foreground != nullptr);
  CHECK(setup.background != nullptr);
  CHECK(setup.quick_mask != nullptr);
  CHECK(setup.extension != nullptr);

  // The chrome above and below the palette (menu bar, options bar, status bar)
  // keeps its height across window resizes, so palette height tracks window
  // height 1:1 and the fitting window height can be derived from the hint.
  const int chrome_height = window.height() - setup.palette->height();
  const int fits_height = setup.palette->sizeHint().height() + chrome_height;
  setup.fits_height = fits_height;

  window.resize(window.width(), fits_height + 24);
  QApplication::processEvents();
  process_events_for(60);
  CHECK(setup.quick_mask->isVisible());
  CHECK(!setup.extension->isVisible());
  // The footer sits at the bottom of the bar, under the tools, never inside the
  // toolbar layout.
  auto* footer = setup.palette->findChild<QWidget*>(QStringLiteral("toolPaletteFooter"));
  CHECK(footer != nullptr);
  if (footer != nullptr) {
    CHECK(footer->isVisible());
    CHECK(footer->geometry().bottom() >= setup.palette->height() - 6);
    CHECK(footer->geometry().top() >
          window.findChild<QToolButton*>(QStringLiteral("zoomToolButton"))->geometry().bottom());
  }

  const int short_height = fits_height - 40;
  CHECK(short_height > 0);
  window.resize(window.width(), short_height);
  QApplication::processEvents();
  process_events_for(60);
  // A minimum-size clamp refusing the resize would make the overflow
  // assertions vacuous, so pin the height that was actually applied.
  CHECK(window.height() == short_height);
  CHECK(setup.extension->isVisible());
  return setup;
}

QString answer_deferred_open_dialog(const std::function<void()>& trigger) {
  QString opened_in;
  bool answered = false;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, [&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    if (dialog == nullptr || !dialog->isVisible()) {
      return;
    }
    poll.stop();
    opened_in = QFileInfo(dialog->directory().absolutePath()).absoluteFilePath();
    answered = true;
    dialog->reject();
  });
  poll.start();
  trigger();
  process_events_until([&] { return answered; }, 10000);
  poll.stop();
  return opened_in;
}

// A QFont holds its size in points OR pixels and the unused accessor returns -1.
// macOS resolves inherited widget fonts by pixel size, so the natural
// `f.setPointSizeF(f.pointSizeF() * k)` silently left every derived font at full
// size there (and spammed "Point size <= 0" through the offscreen suite). The
// pixel-defined cases below are the macOS condition, reproduced on any platform.
void ui_derived_font_sizes_scale_in_points_and_pixels() {
  QFont point_font;
  point_font.setPointSizeF(20.0);
  CHECK(std::abs(patchy::ui::scaled_font(point_font, 0.85).pointSizeF() - 17.0) < 0.0001);
  CHECK(patchy::ui::scaled_font(point_font, 0.85).pixelSize() == -1);
  CHECK(std::abs(patchy::ui::offset_font(point_font, -1, false).pointSizeF() - 19.0) < 0.0001);

  QFont pixel_font;
  pixel_font.setPixelSize(20);
  // The bug: this must shrink, not stay 20 and not become a negative point size.
  CHECK(patchy::ui::scaled_font(pixel_font, 0.85).pixelSize() == 17);
  CHECK(patchy::ui::scaled_font(pixel_font, 0.85).pointSizeF() == -1.0);
  CHECK(patchy::ui::scaled_font(pixel_font, 1.9).pixelSize() == 38);
  CHECK(patchy::ui::offset_font(pixel_font, -1, false).pixelSize() == 19);

  // Floors keep a derived size positive rather than clamping a real one.
  CHECK(patchy::ui::scaled_font(pixel_font, 0.001).pixelSize() == 1);
  QFont small_point_font;
  small_point_font.setPointSizeF(8.0);
  CHECK(patchy::ui::offset_font(small_point_font, -4, false).pointSizeF() >= 7.0);

  // Bold rides along with offset_font; scaling never touches weight.
  CHECK(patchy::ui::offset_font(point_font, 0, true).bold());
  CHECK(!patchy::ui::scaled_font(point_font, 2.0).bold());

  // A non-positive or non-finite scale is refused rather than corrupting the font.
  QFont untouched = point_font;
  patchy::ui::scale_font_size(untouched, 0.0);
  CHECK(std::abs(untouched.pointSizeF() - 20.0) < 0.0001);
  patchy::ui::scale_font_size(untouched, std::numeric_limits<double>::quiet_NaN());
  CHECK(std::abs(untouched.pointSizeF() - 20.0) < 0.0001);
}

void ui_startup_opens_empty_workspace_with_start_panel() {
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("newDocument"));
  }
  patchy::ui::MainWindow window;
  show_window_empty(window);

  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("startPanelNewButton"));
  auto* open_button = window.findChild<QPushButton*>(QStringLiteral("startPanelOpenButton"));
  auto* info = window.findChild<QLabel*>(QStringLiteral("documentInfoLabel"));
  CHECK(tabs != nullptr);
  CHECK(panel != nullptr);
  CHECK(new_button != nullptr);
  CHECK(open_button != nullptr);
  CHECK(info != nullptr);

  // Startup: no auto-created document, the start panel fills the tab area.
  CHECK(tabs->count() == 0);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
  CHECK(panel->isVisible());
  CHECK(panel->size() == tabs->size());
  CHECK(info->text() == QStringLiteral("No document"));
  CHECK(require_action(window, "fileNewAction")->isEnabled());
  CHECK(require_action(window, "fileOpenAction")->isEnabled());
  CHECK(!require_action(window, "fileSaveAction")->isEnabled());
  CHECK(!require_action(window, "filePlaceEmbeddedAction")->isEnabled());
  save_widget_artifact("ui_start_panel", window);

  // The New button runs the regular New Document dialog flow and the panel hides.
  accept_new_document_dialog(400, 300);
  new_button->click();
  QApplication::processEvents();
  CHECK(tabs->count() == 1);
  CHECK(!panel->isVisible());
  CHECK(info->text().contains(QStringLiteral("400 x 300 px")));

  // Closing the last document brings the panel back.
  CHECK(QMetaObject::invokeMethod(tabs, "tabCloseRequested", Qt::DirectConnection, Q_ARG(int, 0)));
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(panel->isVisible());
}

// GitHub issue 626: New..., Clipboard, Open... in that order, in the row the two buttons
// used to fill. Clipboard is File > Open from Clipboard: disabled without an image on the
// clipboard, and a click opens that image as a new document.
void ui_start_panel_clipboard_button_follows_open_from_clipboard() {
  // No recent files: the captures show the buttons without any machine's paths.
  SettingsValueRestorer restore_recent(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().remove(QStringLiteral("recentFiles"));
  QApplication::clipboard()->clear();
  patchy::ui::MainWindow window;
  show_window_empty(window);
  using Access = patchy::ui::MainWindowTestAccess;
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* column = window.findChild<QWidget*>(QStringLiteral("startPanelColumn"));
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("startPanelNewButton"));
  auto* clipboard_button = window.findChild<QPushButton*>(QStringLiteral("startPanelClipboardButton"));
  auto* open_button = window.findChild<QPushButton*>(QStringLiteral("startPanelOpenButton"));
  CHECK(panel != nullptr && column != nullptr && new_button != nullptr && clipboard_button != nullptr &&
        open_button != nullptr);
  if (panel == nullptr || column == nullptr || new_button == nullptr || clipboard_button == nullptr ||
      open_button == nullptr) {
    return;
  }
  CHECK(panel->isVisible());
  CHECK(new_button->text() == QStringLiteral("New..."));
  CHECK(open_button->text() == QStringLiteral("Open..."));
#ifdef Q_OS_WASM
  CHECK(!clipboard_button->isVisible());
  CHECK(!clipboard_button->isEnabled());
#else
  auto* action = require_action(window, "fileOpenClipboardAction");
  CHECK(clipboard_button->text() == QStringLiteral("Clipboard"));
  CHECK(!clipboard_button->toolTip().isEmpty());
  CHECK(clipboard_button->isVisible());
  // The three buttons fit the column, side by side in a row under the header or one under
  // the other beside it (GitHub issue 750 follow-up); checked again below in every language,
  // Light theme included.
  auto* start_panel = qobject_cast<patchy::ui::StartPanel*>(panel);
  CHECK(start_panel != nullptr);
  const auto check_button_row = [&](const QString& context) {
    for (auto* button : {new_button, clipboard_button, open_button}) {
      const auto fits = button->width() >= button->sizeHint().width() &&
                        column->rect().contains(QRect(button->mapTo(column, QPoint(0, 0)), button->size()));
      if (!fits) {
        std::printf("%s: %s is %d px (hint %d) at x %d in a %d px column\n", qPrintable(context),
                    qPrintable(button->text()), button->width(), button->sizeHint().width(), button->x(),
                    column->width());
      }
      CHECK(fits);
    }
    if (start_panel != nullptr && start_panel->buttons_beside_header()) {
      CHECK(new_button->geometry().bottom() < clipboard_button->geometry().top());
      CHECK(clipboard_button->geometry().bottom() < open_button->geometry().top());
    } else {
      CHECK(new_button->geometry().right() < clipboard_button->geometry().left());
      CHECK(clipboard_button->geometry().right() < open_button->geometry().left());
    }
  };
  QApplication::processEvents();
  check_button_row(QStringLiteral("en"));
  CHECK(!action->isEnabled());
  CHECK(!clipboard_button->isEnabled());

  QImage image(23, 17, QImage::Format_RGB32);
  image.fill(QColor(200, 120, 40));
  QApplication::clipboard()->setImage(image);
  QApplication::processEvents();
  CHECK(action->isEnabled());
  CHECK(clipboard_button->isEnabled());
  save_widget_artifact("ui_start_panel_clipboard_enabled", *panel);
  QApplication::clipboard()->setText(QStringLiteral("Plain text is not an image"));
  QApplication::processEvents();
  CHECK(!clipboard_button->isEnabled());
  save_widget_artifact("ui_start_panel_clipboard_disabled", *panel);

  {
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    LanguageRestorer restore_language;
    QApplication::clipboard()->setImage(image);
    for (const auto& language : patchy::ui::LocalizationManager::instance().languages()) {
      patchy::ui::LocalizationManager::instance().set_language(language.code, false);
      // Each nested layout level posts its own LayoutRequest; let the column settle.
      process_events_for(50);
      check_button_row(language.code);
      if (language.code == QStringLiteral("de")) {
        CHECK(clipboard_button->text() == QStringLiteral("Zwischenablage"));
        save_widget_artifact("ui_start_panel_clipboard_light_de", *panel);
      }
    }
  }
  {
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    QApplication::processEvents();
    save_widget_artifact("ui_start_panel_clipboard_light", *panel);
  }

  CHECK(clipboard_button->isEnabled());
  clipboard_button->click();
  QApplication::processEvents();
  CHECK(Access::session_count(window) == 1U);
  CHECK(!panel->isVisible());
  const auto& document = std::as_const(Access::document(window));
  CHECK(document.width() == image.width());
  CHECK(document.height() == image.height());
#endif
  QApplication::clipboard()->clear();
}

void ui_start_panel_recent_files_open_on_click() {
  ensure_artifact_dir();
  const auto recent_path = QFileInfo(QStringLiteral("test-artifacts/start_panel_recent.png")).absoluteFilePath();
  {
    QImage recent_image(48, 32, QImage::Format_RGB32);
    recent_image.fill(QColor(90, 150, 210));
    CHECK(recent_image.save(recent_path));
    auto settings = patchy::ui::app_settings();
    // A dead entry ahead of the live one: the panel list filters to existing files.
    settings.setValue(QStringLiteral("recentFiles"),
                      QStringList{QStringLiteral("Z:/definitely/missing/file.png"), recent_path});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* recent_list = window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList"));
  auto* info = window.findChild<QLabel*>(QStringLiteral("documentInfoLabel"));
  CHECK(tabs != nullptr);
  CHECK(panel != nullptr);
  CHECK(recent_list != nullptr);
  CHECK(info != nullptr);
  CHECK(panel->isVisible());
  CHECK(recent_list->isVisible());
  // The dead entry drops once the background existence check reports back.
  CHECK(process_events_until([&] { return recent_list->count() == 1; }));
  CHECK(recent_list->item(0)->text() == QStringLiteral("start_panel_recent.png"));

  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  int layer_rebuilds = 0;
  QObject::connect(layers->model(), &QAbstractItemModel::modelReset, &window, [&] { ++layer_rebuilds; });

  const auto row_center = recent_list->visualItemRect(recent_list->item(0)).center();
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonPress, row_center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonRelease, row_center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(tabs->count() == 1);
  CHECK(!panel->isVisible());
  CHECK(info->text().contains(QStringLiteral("48 x 32 px")));
  CHECK(layer_rebuilds == 1);
}

void ui_large_document_session_keeps_loading_responsive() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers != nullptr);
  CHECK(panel != nullptr && panel->isVisible());

  patchy::Document document(96, 96, patchy::PixelFormat::rgba8());
  constexpr int row_count = 2048;
  for (int index = 0; index < row_count; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Layer " + std::to_string(index),
                                    solid_pixels(1, 1, patchy::PixelFormat::rgba8(), QColor(80, 140, 210))));
  }
  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS");
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("2000"));

  int rebuilds = 0;
  int partial_row_ticks = 0;
  bool welcome_over_canvas = false;
  bool canvas_unlocked = false;
  QImage first_spinner;
  QImage changed_spinner;
  QImage loading_window;
  QObject::connect(layers->model(), &QAbstractItemModel::modelReset, &window, [&] { ++rebuilds; });
  QTimer heartbeat;
  heartbeat.setInterval(20);
  QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] {
    auto* canvas = window.findChild<patchy::ui::CanvasWidget*>();
    if (canvas == nullptr || layers->count() != row_count ||
        layers->itemWidget(layers->item(0)) == nullptr ||
        layers->itemWidget(layers->item(row_count - 1)) != nullptr) {
      return;
    }
    ++partial_row_ticks;
    welcome_over_canvas = welcome_over_canvas || panel->isVisible();
    canvas_unlocked = canvas_unlocked || !canvas->edit_locked();
    if (!canvas->render_settled() && changed_spinner.isNull()) {
      const auto badge = canvas->grab().toImage().copy((canvas->width() - 168) / 2, 12, 168, 50);
      if (first_spinner.isNull()) {
        first_spinner = badge;
      } else if (!images_equal_rgba(first_spinner, badge)) {
        changed_spinner = badge;
        loading_window = window.grab().toImage();
      }
    }
  });
  heartbeat.start();
  window.add_document_session(std::move(document), QStringLiteral("Many layers"));
  heartbeat.stop();

  auto* canvas = window.findChild<patchy::ui::CanvasWidget*>();
  CHECK(canvas != nullptr);
  CHECK(rebuilds == 1);
  CHECK(partial_row_ticks >= 2);
  CHECK(!welcome_over_canvas);
  CHECK(!canvas_unlocked);
  CHECK(!first_spinner.isNull() && !changed_spinner.isNull());
  ensure_artifact_dir();
  CHECK(loading_window.save(QStringLiteral("test-artifacts/ui_large_document_session_loading.png")));
  CHECK(!canvas->edit_locked());
  CHECK(!panel->isVisible());
  CHECK(layers->count() == row_count);
  for (int row = 0; row < row_count; ++row) {
    CHECK(layers->itemWidget(layers->item(row)) != nullptr);
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
    QApplication::processEvents();
    QThread::msleep(5);
  }
  CHECK(canvas->render_settled());
  save_widget_artifact("ui_large_document_session_loaded", window);
}

void ui_start_panel_recent_files_scroll_and_context_menu() {
  ensure_artifact_dir();
  constexpr int kSeededFiles = 14;  // more rows than the default test window has room for
  QStringList recent_files;
  for (int index = 0; index < kSeededFiles; ++index) {
    const auto path =
        QFileInfo(QStringLiteral("test-artifacts/start_panel_scroll_%1.png").arg(index, 2, 10, QLatin1Char('0')))
            .absoluteFilePath();
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(QColor(40 + index * 8, 120, 200));
    CHECK(image.save(path));
    recent_files << path;
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* recent_list = window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList"));
  CHECK(tabs != nullptr);
  CHECK(recent_list != nullptr);
  CHECK(recent_list->isVisible());

  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  CHECK(panel != nullptr && panel->layout() != nullptr);
  const auto box_bottom = [&] { return recent_list->mapTo(panel, QPoint(0, recent_list->height())).y(); };
  // Where the panel's room ends: its bottom margin (the version sits in the header now).
  const auto panel_floor = [&] { return panel->height() - panel->layout()->contentsMargins().bottom(); };

  // The box asks for every row (GitHub issue 750 follow-up; it was capped at eight). A
  // window with no room for them all gives it what is free down to the bottom margin and it
  // scrolls for the rest, rather than running off the panel.
  CHECK(recent_list->count() == kSeededFiles);
  CHECK(recent_list->sizeHint().height() == kSeededFiles * 40 + 14);
  CHECK(recent_list->height() < kSeededFiles * 40 + 14);
  CHECK(recent_list->height() >= 4 * 40);
  CHECK(recent_list->verticalScrollBar()->maximum() > 0);
  CHECK(box_bottom() <= panel_floor());

  // Tall enough for every row: the box is exactly as tall as its rows and nothing scrolls.
  window.resize(1180, 1400);
  QApplication::processEvents();
  CHECK(process_events_until([&] { return recent_list->height() == kSeededFiles * 40 + 14; }));
  CHECK(recent_list->verticalScrollBar()->maximum() == 0);
  CHECK(box_bottom() <= panel_floor());

  // In between, more rows show than the old cap of eight, and the rest scroll. (The Home
  // Screen has the window's height without the options bar and the status bar.)
  window.resize(1180, 780);
  QApplication::processEvents();
  CHECK(process_events_until([&] { return recent_list->height() < kSeededFiles * 40 + 14; }));
  CHECK(recent_list->count() == kSeededFiles);
  CHECK(recent_list->height() > 8 * 40 + 14);
  CHECK(recent_list->verticalScrollBar()->maximum() > 0);
  CHECK(recent_list->verticalScrollBar()->isVisible());
  CHECK(box_bottom() <= panel_floor());
  CHECK(recent_list->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
  save_widget_artifact("ui_start_panel_recent_scroll", window);

  recent_list->verticalScrollBar()->setValue(recent_list->verticalScrollBar()->maximum());
  QApplication::processEvents();
  CHECK(recent_list->visualItemRect(recent_list->item(kSeededFiles - 1)).intersects(recent_list->viewport()->rect()));

  // Right-click a row: the start panel gets the same menu the Open Recent menu builds.
  QApplication::clipboard()->clear();
  bool saw_context_menu = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* copy_action = find_menu_action_by_text(*menu, QStringLiteral("Copy File Path"));
      auto* explorer_action = find_menu_action_by_text(*menu, QStringLiteral("Open in File Explorer"));
      CHECK(copy_action != nullptr);
      CHECK(explorer_action != nullptr);
      CHECK(copy_action->objectName() == QStringLiteral("recentFileCopyPathAction"));
      CHECK(explorer_action->objectName() == QStringLiteral("recentFileOpenInExplorerAction"));
      copy_action->trigger();
      menu->close();
      saw_context_menu = true;
      return;
    }
    CHECK(false);
  }));

  auto* target_item = recent_list->item(kSeededFiles - 1);
  const auto context_point = recent_list->visualItemRect(target_item).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  recent_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(recent_list->viewport(), &context_event);
  QApplication::processEvents();

  CHECK(saw_context_menu);
  CHECK(QApplication::clipboard()->text() == QDir::toNativeSeparators(recent_files.last()));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("File path copied"));
  // A right-click must never also open the row the way a left-click does.
  CHECK(tabs->count() == 0);
}

// A hovered recent row offers a remove (x) button, and the row's context menu a
// Remove from Recent Files item; either drops only that entry from the stored
// list and never opens it (GitHub issue 157).
void ui_start_panel_recent_row_remove_button_and_menu() {
  ensure_artifact_dir();
  QStringList recent_files;
  for (int index = 0; index < 3; ++index) {
    const auto path =
        QFileInfo(QStringLiteral("test-artifacts/start_panel_remove_%1.png").arg(index)).absoluteFilePath();
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(QColor(60 + index * 40, 90, 160));
    CHECK(image.save(path));
    recent_files << path;
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }
  const auto stored_recent_files = [] {
    auto settings = patchy::ui::app_settings();
    settings.sync();
    return settings.value(QStringLiteral("recentFiles")).toStringList();
  };

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* recent_list = dynamic_cast<patchy::ui::RecentFileList*>(
      window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList")));
  CHECK(tabs != nullptr && recent_list != nullptr);
  CHECK(recent_list->has_remove_button());
  CHECK(recent_list->count() == 3);

  // Hovering the button lights it; the row's own click area is untouched.
  const auto button_center = [recent_list](int row) {
    return patchy::ui::RecentFileList::remove_button_rect(recent_list->visualItemRect(recent_list->item(row)))
        .center();
  };
  send_mouse(*recent_list->viewport(), QEvent::MouseMove, button_center(1), Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(recent_list->remove_button_hovered(1));
  CHECK(!recent_list->remove_button_hovered(0));
  save_widget_artifact("ui_start_panel_recent_remove_hover", window);

  // A press that leaves the button before release removes nothing.
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonPress, button_center(1), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonRelease, recent_list->visualItemRect(recent_list->item(1)).topLeft() + QPoint(12, 8),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(recent_list->count() == 3);
  CHECK(tabs->count() == 0);

  // A click on the button removes that row only and opens nothing.
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonPress, button_center(1), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonRelease, button_center(1), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(recent_list->count() == 2);
  CHECK(!stored_recent_files().contains(recent_files[1]));
  CHECK(stored_recent_files().contains(recent_files[0]));
  CHECK(stored_recent_files().contains(recent_files[2]));

  // The context menu's Remove item does the same.
  bool saw_remove = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* remove_action = find_menu_action_by_text(*menu, QStringLiteral("Remove from Recent Files"));
      CHECK(remove_action != nullptr);
      if (remove_action != nullptr) {
        CHECK(remove_action->objectName() == QStringLiteral("recentFileRemoveAction"));
        remove_action->trigger();
        saw_remove = true;
      }
      menu->close();
      return;
    }
  }));
  const auto context_point = recent_list->visualItemRect(recent_list->item(0)).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  recent_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(recent_list->viewport(), &context_event);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(saw_remove);
  CHECK(tabs->count() == 0);
  CHECK(stored_recent_files() == QStringList{recent_files[2]});
  CHECK(recent_list->count() == 1);
  CHECK(recent_list->item(0)->data(patchy::ui::kRecentPathRole).toString() == recent_files[2]);

  // File > Open Recent File rows carry the same x. The menu stays as it is
  // (the list refills in place) and rebuilds on the next File menu open.
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  auto* file_menu = qobject_cast<QMenu*>(recent_menu->parentWidget());
  CHECK(file_menu != nullptr);
  QMetaObject::invokeMethod(file_menu, "aboutToShow");
  QApplication::processEvents();
  CHECK(recent_menu_paths(*recent_menu) == recent_files);
  auto* menu_list = dynamic_cast<patchy::ui::RecentFileList*>(
      recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList")));
  CHECK(menu_list != nullptr && menu_list->has_remove_button());
  menu_list->resize(menu_list->sizeHint());
  const auto menu_button = patchy::ui::RecentFileList::remove_button_rect(
                               menu_list->visualItemRect(menu_list->item(0)))
                               .center();
  send_mouse(*menu_list->viewport(), QEvent::MouseMove, menu_button, Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(menu_list->remove_button_hovered(0));
  save_widget_artifact("ui_open_recent_menu_remove_hover", *menu_list);
  send_mouse(*menu_list->viewport(), QEvent::MouseButtonPress, menu_button, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*menu_list->viewport(), QEvent::MouseButtonRelease, menu_button, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(!stored_recent_files().contains(recent_files[0]));
  CHECK(menu_list->count() == 2);  // the same list widget, refilled
  CHECK(recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList")) == menu_list);
  QMetaObject::invokeMethod(file_menu, "aboutToShow");
  QApplication::processEvents();
  CHECK(recent_menu_paths(*recent_menu) == (QStringList{recent_files[1], recent_files[2]}));

  // Open Recent Folder shares the list and its x.
  const auto folder_a = QFileInfo(QStringLiteral("test-artifacts")).absoluteFilePath();
  const auto folder_b = QFileInfo(QStringLiteral(".")).absoluteFilePath();
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFolders"), QStringList{folder_a, folder_b});
    settings.sync();
  }
  QMetaObject::invokeMethod(file_menu, "aboutToShow");
  QApplication::processEvents();
  auto* folder_list = dynamic_cast<patchy::ui::RecentFileList*>(
      window.findChild<QListWidget*>(QStringLiteral("fileOpenRecentFolderList")));
  CHECK(folder_list != nullptr && folder_list->has_remove_button() && folder_list->count() == 2);
  folder_list->resize(folder_list->sizeHint());
  const auto folder_button = patchy::ui::RecentFileList::remove_button_rect(
                                 folder_list->visualItemRect(folder_list->item(0)))
                                 .center();
  send_mouse(*folder_list->viewport(), QEvent::MouseButtonPress, folder_button, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*folder_list->viewport(), QEvent::MouseButtonRelease, folder_button, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(folder_list->count() == 1);
  auto settings = patchy::ui::app_settings();
  settings.sync();
  CHECK(settings.value(QStringLiteral("recentFolders")).toStringList() == QStringList{folder_b});
}

// Seth's case: the Open Recent list's x keeps the list where it was, as the start panel's
// does. The scroll position stays and the highlight moves to the entry that took the
// removed row, or to the new last row when the bottom entry went.
void ui_open_recent_menu_remove_keeps_place() {
  ensure_artifact_dir();
  QStringList recent_files;
  for (int index = 0; index < 20; ++index) {
    recent_files << QFileInfo(QStringLiteral("test-artifacts/open_recent_keep_place_%1.png").arg(index))
                        .absoluteFilePath();
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(QColor(40 + index * 10, 90, 160));
    CHECK(image.save(recent_files.last()));
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  if (recent_menu == nullptr) {
    return;
  }
  auto* file_menu = qobject_cast<QMenu*>(recent_menu->parentWidget());
  CHECK(file_menu != nullptr);
  QMetaObject::invokeMethod(file_menu, "aboutToShow");
  QApplication::processEvents();
  auto* list = dynamic_cast<patchy::ui::RecentFileList*>(
      recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList")));
  CHECK(list != nullptr && list->count() == 20);
  if (list == nullptr) {
    return;
  }
  list->resize(list->sizeHint());
  QApplication::processEvents();
  auto* scroll_bar = list->verticalScrollBar();
  CHECK(scroll_bar->maximum() > 0);
  const auto click_remove = [list](int row) {
    const auto button =
        patchy::ui::RecentFileList::remove_button_rect(list->visualItemRect(list->item(row))).center();
    send_mouse(*list->viewport(), QEvent::MouseMove, button, Qt::NoButton, Qt::NoButton);
    send_mouse(*list->viewport(), QEvent::MouseButtonPress, button, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*list->viewport(), QEvent::MouseButtonRelease, button, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  };
  const auto row_path = [list](int row) { return list->item(row)->data(patchy::ui::kRecentPathRole).toString(); };

  // Scrolled down a few rows, a middle entry goes.
  const auto row_height = list->visualItemRect(list->item(0)).height();
  scroll_bar->setValue(row_height * 4);
  QApplication::processEvents();
  const auto scrolled = scroll_bar->value();
  CHECK(scrolled > 0);
  click_remove(8);
  CHECK(list->count() == 19);
  CHECK(row_path(8) == recent_files[9]);
  CHECK(list->currentRow() == 8);
  if (scroll_bar->value() != scrolled) {
    std::printf("scroll after remove %d, before %d\n", scroll_bar->value(), scrolled);
  }
  CHECK(scroll_bar->value() == scrolled);

  // The bottom entry goes: the highlight lands on the new last row.
  scroll_bar->setValue(scroll_bar->maximum());
  QApplication::processEvents();
  click_remove(list->count() - 1);
  CHECK(list->count() == 18);
  CHECK(list->currentRow() == 17);
  CHECK(row_path(17) == recent_files[18]);
  save_widget_artifact("ui_open_recent_menu_remove_keeps_place", *list);
}

// With no document open (the Home screen), every menu-bar command that needs a
// document is disabled: Image > Crop to Selection (Advanced) and Layer > Edit
// Adjustment crashed there, and Layer > Smart Objects stayed enabled (GitHub
// issue 162). Only commands that work without a document stay live. An earlier test can
// leave a file path as clipboard text, which rightly enables Paste here, so start empty.
void ui_empty_workspace_disables_document_commands() {
  QApplication::clipboard()->clear();
  patchy::ui::MainWindow window;
  show_window_empty(window);
  const auto command_id = [&window](const QAction* action) {
    for (const auto& command : window.hotkey_registry().commands()) {
      if (command.action == action) {
        return command.id;
      }
    }
    return QString();
  };
  QStringList enabled;
  std::function<void(QMenu*, const QString&)> walk = [&](QMenu* menu, const QString& path) {
    QMetaObject::invokeMethod(menu, "aboutToShow");  // dynamic menus fill on show
    QApplication::processEvents();
    for (auto* action : menu->actions()) {
      if (action->isSeparator() || qobject_cast<QWidgetAction*>(action) != nullptr || !action->isVisible()) {
        continue;
      }
      const auto label = path + QStringLiteral(" > ") + action->text().remove(QLatin1Char('&'));
      if (action->menu() != nullptr) {
        walk(action->menu(), label);
        continue;
      }
      if (action->isEnabled() && !patchy::ui::command_works_without_document(*action, command_id(action))) {
        enabled << QStringLiteral("%1 [%2 / %3]").arg(label, command_id(action), action->objectName());
      }
    }
  };
  for (auto* top : window.menuBar()->actions()) {
    if (top->menu() != nullptr) {
      walk(top->menu(), top->text().remove(QLatin1Char('&')));
    }
  }
  for (const auto& line : enabled) {
    std::printf("  enabled without a document: %s\n", line.toUtf8().constData());
  }
  CHECK(enabled.isEmpty());
}

void ui_start_panel_recent_filter_narrows_rows_and_opens_match() {
  ensure_artifact_dir();
  // An empty kRecentPathRole path marks the no-match placeholder (ui/recent_file_list.hpp).
  using patchy::ui::kRecentPathRole;
  QStringList recent_files;
  for (const auto* name : {"start_panel_filter_alpha", "start_panel_filter_beta", "start_panel_filter_gamma"}) {
    const auto path =
        QFileInfo(QStringLiteral("test-artifacts/%1.png").arg(QLatin1String(name))).absoluteFilePath();
    QImage image(32, 24, QImage::Format_RGB32);
    image.fill(QColor(70, 130, 180));
    CHECK(image.save(path));
    recent_files << path;
  }

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* recent_list = window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  CHECK(tabs != nullptr);
  CHECK(panel != nullptr);
  CHECK(recent_list != nullptr);
  CHECK(filter_edit != nullptr);
  CHECK(filter_edit->isVisible());
  CHECK(filter_edit->text().isEmpty());
  CHECK(recent_list->count() == 3);
  // The panel opens with the filter focused, so a name can be typed straight away.
  CHECK(window.focusWidget() == filter_edit);

  filter_edit->setText(QStringLiteral("beta"));
  QApplication::processEvents();
  CHECK(recent_list->count() == 1);
  CHECK(recent_list->item(0)->text() == QStringLiteral("start_panel_filter_beta.png"));

  // The clear button sits centered inside the field. The application QToolButton
  // rule's 26 px minimum used to be applied to it as a real minimum size, which
  // pushed the x below the 24 px edit's bottom border.
  // Qt names the clear action, not the button, so this finds it by type.
  auto* clear_button = filter_edit->findChild<QToolButton*>();
  CHECK(clear_button != nullptr);
  CHECK(clear_button->isVisible());
  CHECK(clear_button->height() <= filter_edit->height());
  CHECK(clear_button->geometry().right() < filter_edit->width());
  CHECK(std::abs(clear_button->geometry().center().y() - filter_edit->rect().center().y()) <= 1);

  // A bare folder name no longer matches (GitHub issue 158: a folder called JPG made
  // "jpg" match everything); a token with a slash reaches the folder path.
  filter_edit->setText(QStringLiteral("test-artifacts"));
  QApplication::processEvents();
  CHECK(recent_list->count() == 1);  // the placeholder row only
  filter_edit->setText(QStringLiteral("test-artifacts/"));
  QApplication::processEvents();
  CHECK(recent_list->count() == 3);

  // Nothing matching keeps the box in place with one dimmed placeholder row that
  // opens no document when clicked.
  filter_edit->setText(QStringLiteral("no-such-recent-file"));
  QApplication::processEvents();
  CHECK(recent_list->isVisible());
  CHECK(recent_list->count() == 1);
  CHECK(recent_list->item(0)->data(kRecentPathRole).toString().isEmpty());
  // The clear button fades in on a property animation, so the artifact needs the
  // event loop to run before it shows the x in its final place.
  process_events_for(250);
  save_widget_artifact("ui_start_panel_recent_filter", window);
  const auto placeholder_center = recent_list->visualItemRect(recent_list->item(0)).center();
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonPress, placeholder_center, Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*recent_list->viewport(), QEvent::MouseButtonRelease, placeholder_center, Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(panel->isVisible());

  // Enter opens the top match without touching the mouse.
  filter_edit->setText(QStringLiteral("gamma"));
  QApplication::processEvents();
  CHECK(recent_list->count() == 1);
  send_key(*filter_edit, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(tabs->count() == 1);
  CHECK(!panel->isVisible());
  CHECK(tabs->tabText(0) == QStringLiteral("start_panel_filter_gamma.png"));

  // The filter starts clean every time the panel comes back.
  CHECK(QMetaObject::invokeMethod(tabs, "tabCloseRequested", Qt::DirectConnection, Q_ARG(int, 0)));
  QApplication::processEvents();
  CHECK(panel->isVisible());
  CHECK(filter_edit->text().isEmpty());
  CHECK(recent_list->count() == 3);
}

// A file opened and closed again is the first row of the Home screen's Recent Files list,
// in view, without a restart, however it was opened and wherever the list was scrolled
// (Seth, November 2026); File > Open Recent File agrees.
void ui_start_panel_recent_list_follows_open_and_close() {
  using Access = patchy::ui::MainWindowTestAccess;
  using patchy::ui::kRecentPathRole;
  ensure_artifact_dir();
  const auto dir = QFileInfo(QStringLiteral("test-artifacts/start_panel_follow")).absoluteFilePath();
  CHECK(QDir().mkpath(dir));
  const auto make = [&dir](const char* name) {
    const auto path = dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png");
    QImage image(24, 16, QImage::Format_RGB32);
    image.fill(QColor(70, 130, 180));
    CHECK(image.save(path));
    return path;
  };
  const auto a = make("follow_a");
  const auto b = make("follow_b");
  const auto c = make("follow_c");
  const auto d = make("follow_d");
  const auto e = dir + QStringLiteral("/follow_e.png");
  QFile::remove(e);

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  SettingsValueRestorer open_dir_restorer(QStringLiteral("lastOpenDirectory"));
  SettingsValueRestorer save_dir_restorer(QStringLiteral("lastSaveDirectory"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{a, b, c});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* list = window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(tabs != nullptr && panel != nullptr && list != nullptr && filter_edit != nullptr && recent_menu != nullptr);
  const auto rows = [list] {
    QStringList paths;
    for (int row = 0; row < list->count(); ++row) {
      paths << list->item(row)->data(kRecentPathRole).toString();
    }
    return paths;
  };
  // The Home screen list and File > Open Recent File both hold exactly `wanted`, newest first.
  const auto expect = [&](const char* step, const QStringList& wanted) {
    QApplication::processEvents();
    const bool matches = panel->isVisible() && rows() == wanted && recent_menu_paths(*recent_menu) == wanted;
    if (!matches) {
      std::cerr << "recent lists after \"" << step << "\": panel " << rows().join(QStringLiteral(" | ")).toStdString()
                << "; menu " << recent_menu_paths(*recent_menu).join(QStringLiteral(" | ")).toStdString() << '\n';
    }
    CHECK(matches);
  };
  const auto close_all = [&] {
    while (tabs->count() > 0) {
      CHECK(Access::close_document_tab(window, 0));
    }
    QApplication::processEvents();
  };
  const auto click_row = [&](int row) {
    const auto center = list->visualItemRect(list->item(row)).center();
    send_mouse(*list->viewport(), QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*list->viewport(), QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  expect("start", {a, b, c});

  // A file not in the history yet.
  Access::open_document_path_as_user(window, d);
  CHECK(tabs->count() == 1);
  close_all();
  expect("new file", {d, a, b, c});

  // A row that is not the first.
  click_row(2);
  CHECK(tabs->count() == 1);
  close_all();
  expect("row 2", {b, d, a, c});

  // A filtered row.
  filter_edit->setText(QStringLiteral("follow_c"));
  QApplication::processEvents();
  CHECK(list->count() == 1);
  click_row(0);
  CHECK(tabs->count() == 1);
  close_all();
  expect("filtered row", {c, b, d, a});

  // Two documents, closed newest first and oldest first.
  Access::open_document_path_as_user(window, a);
  Access::open_document_path_as_user(window, d);
  CHECK(tabs->count() == 2);
  close_all();
  expect("two documents", {d, a, c, b});

  // A floated document closed through its window.
  Access::open_document_path_as_user(window, b);
  Access::float_active_document(window);
  QApplication::processEvents();
  CHECK(Access::active_session_is_floated(window));
  {
    auto* canvas = window.findChild<patchy::ui::CanvasWidget*>();
    CHECK(canvas != nullptr && canvas->window() != &window);
    canvas->window()->close();
  }
  CHECK(process_events_until([&] { return Access::session_count(window) == 0U; }));
  expect("float window", {b, d, a, c});

  // Save As to a new name, then close.
  Access::open_document_path_as_user(window, c);
  CHECK(Access::save_document_to_path(window, e));
  close_all();
  expect("save as", {e, c, b, d, a});

  // The list settles: later ticks of the refresh timer keep it.
  process_events_for(2600);
  expect("after a refresh tick", {e, c, b, d, a});

  // A file the background check found missing, which exists again when it is opened.
  const auto never = dir + QStringLiteral("/follow_never_there.png");
  CHECK(QFile::remove(d));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{e, c, b, d, a, never});
    settings.sync();
  }
  CHECK(process_events_until([&] { return rows() == QStringList({e, c, b, a}); }, 8000));
  CHECK(make("follow_d") == d);
  Access::open_document_path_as_user(window, d);
  CHECK(tabs->count() == 1);
  close_all();
  expect("missing, then back", {d, e, c, b, a});
  process_events_for(2600);
  expect("missing, then back, after a refresh tick", {d, e, c, b, a});

  // A long list scrolled to its end: a row opened from there and closed is the first row
  // IN VIEW. The rows are refilled in one layout pass, so a list as long as before kept
  // its scroll position, the opened file moved out of view above it, and the list looked
  // as if nothing had changed until a restart.
  QStringList many;
  for (int index = 0; index < 14; ++index) {
    many << make(QStringLiteral("follow_many_%1").arg(index, 2, 10, QLatin1Char('0')).toLatin1().constData());
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), many);
    settings.sync();
  }
  CHECK(process_events_until([&] { return rows() == many; }, 6000));
  auto* bar = list->verticalScrollBar();
  CHECK(bar->maximum() > 0);
  bar->setValue(bar->maximum());
  QApplication::processEvents();
  CHECK(bar->value() == bar->maximum());
  click_row(13);
  CHECK(tabs->count() == 1);
  close_all();
  auto moved = many;
  moved.move(13, 0);
  expect("scrolled row", moved);
  process_events_for(100);  // the refilled rows' layout
  save_widget_artifact("ui_start_panel_recent_follows_open_and_close", window);
  CHECK(bar->value() == 0);
  CHECK(list->visualItemRect(list->item(0)).intersects(list->viewport()->rect()));

  // A change made while the window is hidden reaches the panel as well: a recent file
  // that has vanished is dropped when it is asked for.
  window.hide();
  QApplication::processEvents();
  CHECK(QFile::remove(moved[1]));
  Access::open_recent_document(window, moved[1]);
  CHECK(tabs->count() == 0);
  window.show();
  QApplication::processEvents();
  auto dropped = moved;
  dropped.removeAt(1);
  expect("hidden window", dropped);
}

// A click on the empty start panel, or Escape, takes focus out of the recent filter,
// so Ctrl+V reaches Edit > Paste and opens a copied file path instead of typing it.
void ui_start_panel_background_click_frees_ctrl_v_for_path_paste() {
  using Access = patchy::ui::MainWindowTestAccess;
  ensure_artifact_dir();
  QApplication::clipboard()->clear();
  const auto path = QFileInfo(QStringLiteral("test-artifacts/start_panel_focus_paste.png")).absoluteFilePath();
  QImage image(7, 5, QImage::Format_RGB32);
  image.fill(QColor(90, 160, 60));
  CHECK(image.save(path));

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{path});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  auto* title = window.findChild<QLabel*>(QStringLiteral("startPanelTitle"));
  CHECK(panel != nullptr);
  CHECK(filter_edit != nullptr);
  CHECK(title != nullptr);
  if (panel == nullptr || filter_edit == nullptr || title == nullptr) return;
  CHECK(window.focusWidget() == filter_edit);
  const auto native_path = QDir::toNativeSeparators(path);
  QApplication::clipboard()->setText(QStringLiteral("\"%1\"").arg(native_path));
  QApplication::processEvents();

  // Control: with the filter focused, Ctrl+V types the path into it.
  QTest::keyClick(filter_edit, Qt::Key_V, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(filter_edit->text().contains(native_path));
  CHECK(Access::session_count(window) == 0U);
  filter_edit->clear();

  // A click on the panel's empty margin moves focus to the panel itself.
  QTest::mouseClick(panel, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
  QApplication::processEvents();
  CHECK(window.focusWidget() == panel);
  CHECK(!filter_edit->hasFocus());

  // Clicking the filter takes focus back for typing; a click on a label leaves it again.
  QTest::mouseClick(filter_edit, Qt::LeftButton, Qt::NoModifier, filter_edit->rect().center());
  QApplication::processEvents();
  CHECK(filter_edit->hasFocus());
  QTest::keyClicks(filter_edit, QStringLiteral("zz"));
  CHECK(filter_edit->text() == QStringLiteral("zz"));
  filter_edit->clear();
  QTest::mouseClick(title, Qt::LeftButton, Qt::NoModifier, title->rect().center());
  QApplication::processEvents();
  CHECK(window.focusWidget() == panel);

  // Escape in the filter leaves it too.
  filter_edit->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  CHECK(filter_edit->hasFocus());
  QTest::keyClick(filter_edit, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(window.focusWidget() == panel);

#ifndef Q_OS_WASM
  // With the panel focused, Ctrl+V opens the copied path.
  QTest::keyClick(panel, Qt::Key_V, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(Access::session_count(window) == 1U);
  const auto path_key = [](const QString& value) { return QDir::cleanPath(QDir::fromNativeSeparators(value)); };
  CHECK(path_key(Access::active_session_path(window)) == path_key(path));
  CHECK(filter_edit->text().isEmpty());
#endif
  QApplication::clipboard()->clear();
}

void ui_start_panel_shows_about_info_and_update_status() {
  patchy::ui::MainWindow window;
  show_window_empty(window);

  auto* panel = window.findChild<patchy::ui::StartPanel*>(QStringLiteral("startPanel"));
  CHECK(panel != nullptr);
  CHECK(panel->isVisible());

  // The about branding lives on the panel: the tagline and the credit line in the header
  // beside the logo, the version in the footer (GitHub issue 750).
  auto* column = window.findChild<QWidget*>(QStringLiteral("startPanelColumn"));
  CHECK(column != nullptr);
  auto* tagline = window.findChild<QLabel*>(QStringLiteral("startPanelTagline"));
  CHECK(tagline != nullptr);
  CHECK(tagline->text() == QStringLiteral("Open source photo editing. Free forever, no subscriptions."));
  auto* version = window.findChild<QLabel*>(QStringLiteral("startPanelVersion"));
  CHECK(version != nullptr);
  // The number comes from the configure-time generated patchy_version.hpp
  // (cmake/patchy_version.hpp.in), so the label must show the configured
  // version verbatim: an empty or placeholder value means the header broke.
  CHECK(version->text() == QStringLiteral("Version %1 (built %2)")
                               .arg(QStringLiteral(PATCHY_VERSION), patchy::ui::build_timestamp_text()));
  CHECK(!QStringLiteral(PATCHY_VERSION).isEmpty());
  CHECK(QStringLiteral(PATCHY_VERSION) != QStringLiteral("0.0.0"));
  auto* credit = window.findChild<QLabel*>(QStringLiteral("startPanelCredit"));
  CHECK(credit != nullptr);
  CHECK(credit->textFormat() == Qt::RichText);
  CHECK(credit->openExternalLinks());
  // "Created by Seth A. Robinson (rtsoft.com)": the name is plain text, the website the link.
  CHECK(credit->text().startsWith(QStringLiteral("Created by Seth A. Robinson (<a ")));
  CHECK(credit->text().contains(QStringLiteral("href=\"https://rtsoft.com\">rtsoft.com</a>)")));
  CHECK(!credit->text().contains(QStringLiteral("github.com")));
  CHECK(!credit->text().contains(QStringLiteral("@link_text")));
  // The credit sits in the header, under the tagline; the version with its build date sits
  // there too, directly under the title and above the tagline (Seth, November 26, 2026).
  CHECK(column->isAncestorOf(tagline));
  CHECK(column->isAncestorOf(credit));
  CHECK(credit->mapTo(panel, QPoint(0, 0)).y() >= tagline->mapTo(panel, QPoint(0, tagline->height())).y());
  auto* title = window.findChild<QLabel*>(QStringLiteral("startPanelTitle"));
  CHECK(title != nullptr);
  CHECK(column->isAncestorOf(version));
  CHECK(version->mapTo(panel, QPoint(0, 0)).y() >= title->mapTo(panel, QPoint(0, title->height())).y());
  CHECK(version->mapTo(panel, QPoint(0, version->height())).y() <= tagline->mapTo(panel, QPoint(0, 0)).y());
  CHECK(version->mapTo(panel, QPoint(0, 0)).x() == title->mapTo(panel, QPoint(0, 0)).x());
  // The contributor credits belong to the About dialog alone, and the line about dropping
  // files is gone (dropping still works).
  CHECK(window.findChild<QLabel*>(QStringLiteral("startPanelContributors")) == nullptr);
  CHECK(window.findChild<QLabel*>(QStringLiteral("startPanelHint")) == nullptr);

  // The repository follows the credit on the same line (ui_start_panel_tagline_takes_one_line_
  // and_wraps_when_narrow measures the line and its fold). "Seth's site:" is gone.
  const auto link_labels = panel->findChildren<QLabel*>(QStringLiteral("startPanelHome"));
  CHECK(link_labels.size() == 1);
  const auto* repository = link_labels.front();
  CHECK(repository->textFormat() == Qt::RichText);
  CHECK(repository->textInteractionFlags().testFlag(Qt::LinksAccessibleByMouse));
  CHECK(repository->openExternalLinks());
  CHECK(column->isAncestorOf(repository));
  CHECK(repository->text().startsWith(QStringLiteral("GitHub: <a ")));
  CHECK(repository->text().contains(
      QStringLiteral("href=\"https://github.com/SethRobinson/Patchy\">SethRobinson/Patchy</a>")));
  CHECK(repository->mapTo(panel, QPoint(0, 0)).y() >= credit->mapTo(panel, QPoint(0, 0)).y());
  for (const auto* label : panel->findChildren<QLabel*>()) {
    CHECK(!label->text().contains(QStringLiteral("Seth's site")));
  }

  // The update-status line at the bottom of the panel stays hidden until a status is pushed
  // and hides again when cleared. It is the only thing down there, under everything else.
  auto* status = window.findChild<QLabel*>(QStringLiteral("startPanelUpdateStatus"));
  CHECK(status != nullptr);
  CHECK(!status->isVisible());
  CHECK(!column->isAncestorOf(status));
  panel->set_update_status(QStringLiteral("Update available: Patchy 9.99."));
  QApplication::processEvents();
  CHECK(status->isVisible());
  CHECK(status->text() == QStringLiteral("Update available: Patchy 9.99."));
  CHECK(status->mapTo(panel, QPoint(0, 0)).y() >= column->mapTo(panel, QPoint(0, column->height())).y());
  CHECK(status->mapTo(panel, QPoint(0, status->height())).y() <= panel->height());
  save_widget_artifact("ui_start_panel_about_info", window);
  panel->set_update_status(QString());
  CHECK(!status->isVisible());
}

// GitHub issue 163: the Window menu lists every side panel and both toolbars as checkable
// entries, the panels alphabetically, then Tool Palette and Tool Options as a pair between
// separators (GitHub issue 513), with the document-window commands under Window > Arrange.
// Picking a closed, background-tab or collapsed panel brings it forward expanded; picking
// one already in front closes it.
// A checked Window menu entry hides its panel even while the panel is collapsed
// (GitHub issue 234); choosing it again shows the panel, expanded.
void ui_window_menu_hides_collapsed_panel() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  // History has a section of its own (a tab behind another one comes forward instead).
  auto* history_toggle = window.findChild<QToolButton*>(QStringLiteral("historyDockCollapseButton"));
  auto* history_entry = require_action(window, "windowPanelHistoryAction");
  CHECK(column != nullptr && window_menu != nullptr && history_toggle != nullptr);
  if (column == nullptr || window_menu == nullptr || history_toggle == nullptr) {
    return;
  }
  const auto history = QStringLiteral("historyDock");
  if (!column->panel_expanded(history)) {
    history_toggle->click();
    QApplication::processEvents();
  }
  CHECK(column->panel_expanded(history));
  history_toggle->click();
  QApplication::processEvents();
  CHECK(column->panel_visible(history));
  CHECK(!column->panel_expanded(history));
  emit window_menu->aboutToShow();
  QApplication::processEvents();
  CHECK(history_entry->isChecked());

  history_entry->trigger();
  QApplication::processEvents();
  CHECK(!column->panel_visible(history));
  CHECK(column->section_widget(history)->isHidden());
  CHECK(!history_entry->isChecked());

  history_entry->trigger();
  QApplication::processEvents();
  CHECK(column->panel_visible(history));
  CHECK(column->section_widget(history)->isVisible());
  CHECK(column->panel_expanded(history));
  CHECK(history_toggle->isChecked());
  CHECK(history_entry->isChecked());
}

// F6, F7 and F8 show the Color, Layers and Info panels and bring them to the front; the
// same key on a panel already in front hides it (GitHub issue 469). Brush Dynamics and Effects
// has a command of its own with no key, which shows and hides the Brush tool's floating Dynamics
// window (ui_brush_window_commands_show_and_hide_their_windows).
void ui_window_panel_hotkeys_show_and_hide_panels() {
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QStringLiteral("Panel keys"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  struct PanelKey {
    const char* panel_id;
    const char* action_name;
    const char* hotkey_id;
    Qt::Key key;
  };
  const PanelKey keys[] = {{"colorDock", "windowPanelColorAction", "window.panel_color", Qt::Key_F6},
                           {"layersDock", "windowPanelLayersAction", "window.panel_layers", Qt::Key_F7},
                           {"infoDock", "windowPanelInfoAction", "window.panel_info", Qt::Key_F8}};
  const auto press = [&](Qt::Key key) {
    canvas->setFocus();
    QTest::keyClick(canvas, key);
    QApplication::processEvents();
  };
  for (const auto& entry : keys) {
    const auto id = QString::fromLatin1(entry.panel_id);
    auto* action = require_action(window, entry.action_name);
    const auto* command = window.hotkey_registry().find_command(QString::fromLatin1(entry.hotkey_id));
    CHECK(command != nullptr && command->action == action);
    CHECK(command != nullptr && command->default_shortcuts == QList<QKeySequence>{QKeySequence(entry.key)});
    CHECK(action->shortcuts().contains(QKeySequence(entry.key)));
    // Start from a closed panel: the key opens it in front, expanded.
    column->set_panel_visible(id, false);
    QApplication::processEvents();
    press(entry.key);
    CHECK(column->panel_visible(id));
    CHECK(column->panel_in_front(id));
    CHECK(column->panel_expanded(id));
    CHECK(column->section_widget(id)->isVisible());
    CHECK(action->isChecked());
    // In front: the same key hides it (a tab group's other tabs stay).
    press(entry.key);
    CHECK(!column->panel_visible(id));
    CHECK(!action->isChecked());
    press(entry.key);
    CHECK(column->panel_visible(id) && column->panel_in_front(id));
  }
  // A tab behind another of its group comes to the front instead of closing.
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  column->bring_to_front(channels);
  QApplication::processEvents();
  CHECK(column->panel_in_front(channels) && !column->panel_in_front(layers));
  press(Qt::Key_F7);
  CHECK(column->panel_visible(layers) && column->panel_in_front(layers));

  // F5 stays Force Refresh.
  CHECK(require_action(window, "windowForceRefreshAction")->shortcuts().contains(QKeySequence(Qt::Key_F5)));

  auto* brush_settings = require_action(window, "windowBrushSettingsAction");
  const auto* brush_command = window.hotkey_registry().find_command(QStringLiteral("window.brush_settings"));
  CHECK(brush_command != nullptr && brush_command->action == brush_settings);
  CHECK(brush_command != nullptr && brush_command->default_shortcuts.isEmpty());
  CHECK(brush_settings->shortcuts().isEmpty());
  CHECK(brush_settings->text().remove(QLatin1Char('&')) == QStringLiteral("Brush Dynamics and Effects"));
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  QApplication::processEvents();
  // The entry opens the floating Brush Dynamics and Effects window (GitHub issue 506 follow-up).
  const auto clear_window_state = [] {
    for (const auto* key : {"brushes/settingsWindowOpen", "brushes/settingsWindowSize", "brushes/tipsWindowOpen",
                            "brushes/tipsWindowSize"}) {
      patchy::ui::app_settings().remove(QLatin1String(key));
    }
  };
  clear_window_state();
  brush_settings->trigger();
  const auto window_open = [](const char* name) {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
        return widget;
      }
    }
    return static_cast<QWidget*>(nullptr);
  };
  CHECK(process_events_until([&] { return window_open("brushSettingsWindow") != nullptr; }));
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Brush);
  if (auto* settings_window = window_open("brushSettingsWindow"); settings_window != nullptr) {
    save_widget_artifact("ui_window_brush_settings_popup", *settings_window);
    settings_window->close();
    QApplication::processEvents();
  }
  // Brush Tips has its own command, no key either.
  auto* brush_tips = require_action(window, "windowBrushTipsAction");
  const auto* tips_command = window.hotkey_registry().find_command(QStringLiteral("window.brush_tips"));
  CHECK(tips_command != nullptr && tips_command->action == brush_tips);
  CHECK(tips_command != nullptr && tips_command->default_shortcuts.isEmpty());
  brush_tips->trigger();
  CHECK(process_events_until([&] { return window_open("brushTipsWindow") != nullptr; }));
  if (auto* tips_window = window_open("brushTipsWindow"); tips_window != nullptr) {
    tips_window->close();
    QApplication::processEvents();
  }
  clear_window_state();
}

void ui_window_menu_lists_panels_and_toolbars() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  auto* arrange_menu = window.findChild<QMenu*>(QStringLiteral("windowArrangeMenu"));
  CHECK(column != nullptr && window_menu != nullptr && arrange_menu != nullptr);
  if (column == nullptr || window_menu == nullptr || arrange_menu == nullptr) {
    return;
  }
  CHECK(window_menu->actions().contains(arrange_menu->menuAction()));
  for (const char* name : {"windowFloatDocumentAction", "windowDockDocumentAction", "windowFloatAllAction",
                           "windowConsolidateTabsAction", "windowTileAction", "windowCascadeAction"}) {
    CHECK(arrange_menu->actions().contains(require_action(window, name)));
    CHECK(!window_menu->actions().contains(require_action(window, name)));
  }

  emit window_menu->aboutToShow();
  QApplication::processEvents();
  QStringList entry_texts;
  for (auto* action : window_menu->actions()) {
    if (action->isCheckable()) {
      entry_texts << action->text().remove(QLatin1Char('&'));
      // Every panel is open on a first launch but Assets (GitHub issue 751) and Glyphs (GitHub
      // issue 900), which this menu opens. The two floating brush windows (GitHub issue 869) and the Foreground
      // Color window (GitHub issue 886) start closed.
      CHECK(action->isChecked() == (action->objectName() != QStringLiteral("windowPanelAssetsAction") &&
                                    action->objectName() != QStringLiteral("windowPanelGlyphsAction") &&
                                    action->objectName() != QStringLiteral("windowForegroundColorAction") &&
                                    !action->objectName().startsWith(QStringLiteral("windowBrush"))));
    }
  }
  CHECK(entry_texts == QStringList({QStringLiteral("Assets"), QStringLiteral("Brush Dynamics and Effects"),
                                    QStringLiteral("Brush Tips"), QStringLiteral("Channels"), QStringLiteral("Color"),
                                    QStringLiteral("Foreground Color"), QStringLiteral("Glyphs"), QStringLiteral("History"),
                                    QStringLiteral("Info"), QStringLiteral("Layers"), QStringLiteral("Palette"),
                                    QStringLiteral("Paths"), QStringLiteral("Properties"),
                                    QStringLiteral("Tool Palette"), QStringLiteral("Tool Options"),
                                    QStringLiteral("Show Panel Titles")}));
  // The toolbar pair stands apart: a separator before Tool Palette, then Tool Options and the
  // Tool Palette Layout submenu (GitHub issue 865), a separator, then Show Panel Titles and
  // Reset Panels. Customize Tool Palette... is in that submenu, not a row of its own.
  {
    CHECK(!window_menu->actions().contains(require_action(window, "windowCustomizeToolPaletteAction")));
    const auto actions = window_menu->actions();
    auto* palette_toggle = window.findChild<QToolBar*>(QStringLiteral("toolPalette"))->toggleViewAction();
    auto* options_toggle = window.findChild<QToolBar*>(QStringLiteral("Options"))->toggleViewAction();
    auto* position_menu = window.findChild<QMenu*>(QStringLiteral("windowToolPalettePositionMenu"));
    CHECK(position_menu != nullptr);
    const auto at = actions.indexOf(palette_toggle);
    CHECK(at > 0 && at + 5 < actions.size());
    if (at > 0 && at + 5 < actions.size() && position_menu != nullptr) {
      CHECK(actions[at - 1]->isSeparator());
      CHECK(actions[at + 1] == options_toggle);
      CHECK(actions[at + 2] == position_menu->menuAction());
      CHECK(actions[at + 3]->isSeparator());
      CHECK(actions[at + 4] == require_action(window, "windowShowPanelTitlesAction"));
      CHECK(actions[at + 5] == require_action(window, "windowResetPanelsAction"));
      CHECK(!actions[at - 2]->isSeparator());
    }
    CHECK(require_action(window, "windowShowPanelTitlesAction")->menuRole() == QAction::NoRole);
    CHECK(options_toggle->menuRole() == QAction::NoRole);
  }

  const auto history = QStringLiteral("historyDock");
  auto* history_toggle = window.findChild<QToolButton*>(QStringLiteral("historyDockCollapseButton"));
  auto* history_entry = require_action(window, "windowPanelHistoryAction");
  CHECK(history_toggle != nullptr);
  if (history_toggle == nullptr) {
    return;
  }
  // In front and expanded: the entry closes it, and the next pick brings it back.
  // A collapsed panel closes the same way (ui_window_menu_hides_collapsed_panel).
  history_toggle->setChecked(true);
  QApplication::processEvents();
  CHECK(column->panel_expanded(history));
  history_entry->trigger();
  QApplication::processEvents();
  CHECK(!column->panel_visible(history));
  CHECK(column->section_widget(history)->isHidden());
  CHECK(!history_entry->isChecked());
  history_entry->trigger();
  QApplication::processEvents();
  CHECK(column->panel_visible(history) && column->section_widget(history)->isVisible());
  CHECK(history_entry->isChecked());

  // Behind another tab of its group: the entry brings its tab forward instead of closing it.
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  CHECK(column->panel_in_front(layers) && !column->panel_in_front(channels));
  require_action(window, "windowPanelChannelsAction")->trigger();
  QApplication::processEvents();
  CHECK(column->panel_in_front(channels));
  CHECK(column->panel_visible(layers));
  require_action(window, "windowPanelLayersAction")->trigger();
  QApplication::processEvents();
  CHECK(column->panel_in_front(layers));
  CHECK(column->panel_visible(channels));

  // The toolbars keep Qt's own toggle.
  auto* tool_palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  CHECK(tool_palette != nullptr);
  if (tool_palette != nullptr) {
    CHECK(window_menu->actions().contains(tool_palette->toggleViewAction()));
    tool_palette->toggleViewAction()->trigger();
    QApplication::processEvents();
    CHECK(tool_palette->isHidden());
    tool_palette->toggleViewAction()->trigger();
    QApplication::processEvents();
    CHECK(!tool_palette->isHidden());
  }

  // Captures for review: test-artifacts/menu_windowMenu.png and menu_windowArrangeMenu.png.
  for (auto* menu : {window_menu, arrange_menu}) {
    emit window_menu->aboutToShow();
    menu->popup(window.mapToGlobal(QPoint(40, 40)));
    QApplication::processEvents();
    save_widget_artifact("menu_" + menu->objectName().toStdString(), *menu);
    menu->hide();
  }
}

// GitHub issue 879: the open documents sit in Window > Documents, so the Window menu is as
// tall with a dozen documents open as with one. They used to be rows of the menu itself, which
// outgrew a small screen.
void ui_window_menu_keeps_open_documents_in_a_submenu() {
  using Access = patchy::ui::MainWindowTestAccess;
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  auto* documents_menu = window.findChild<QMenu*>(QStringLiteral("windowDocumentsMenu"));
  CHECK(window_menu != nullptr && documents_menu != nullptr);
  if (window_menu == nullptr || documents_menu == nullptr) {
    return;
  }
  auto* documents_row = documents_menu->menuAction();
  CHECK(documents_row->text() == QStringLiteral("&Documents"));
  CHECK(documents_row->menuRole() == QAction::NoRole);

  // The submenu ends the Window menu, after a separator of its own.
  const auto rows = window_menu->actions();
  CHECK(rows.size() > 2 && rows.back() == documents_row && rows[rows.size() - 2]->isSeparator());
  if (rows.size() <= 2 || rows.back() != documents_row) {
    return;
  }
  auto* separator = rows[rows.size() - 2];

  const auto open_window_menu = [&] {
    window_menu->popup(window.mapToGlobal(QPoint(40, 0)));
    QApplication::processEvents();
    CHECK(window_menu->isVisible());
  };
  const auto close_menus = [&] {
    documents_menu->hide();
    window_menu->hide();
    QApplication::processEvents();
  };
  struct Measured {
    int height{0};
    qsizetype rows{0};
  };
  const auto measure = [&] {
    open_window_menu();
    const auto actions = window_menu->actions();
    const Measured measured{window_menu->sizeHint().height(),
                            std::count_if(actions.begin(), actions.end(), [](const QAction* action) {
                              return action->isVisible() && !action->isSeparator();
                            })};
    for (const auto* action : actions) {
      CHECK(!action->objectName().startsWith(QStringLiteral("windowDocument")));
    }
    close_menus();
    return measured;
  };
  const auto check_hidden_without_documents = [&] {
    CHECK(Access::session_count(window) == 0);
    const auto measured = measure();
    CHECK(!documents_row->isVisible());
    CHECK(!separator->isVisible());
    CHECK(documents_menu->actions().isEmpty());
    return measured;
  };
  const auto empty = check_hidden_without_documents();

  const auto add_document = [&](const QString& title) {
    window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), title);
    QApplication::processEvents();
  };
  add_document(QStringLiteral("Portrait"));
  const auto one = measure();
  CHECK(documents_row->isVisible() && separator->isVisible());
  CHECK(one.rows == empty.rows + 1);
  CHECK(one.height > empty.height);
  CHECK(documents_menu->actions().size() == 1);

  add_document(QStringLiteral("Landscape"));
  add_document(QStringLiteral("Poster"));
  const auto three = measure();
  std::printf("  Window menu: %d px with no document, %d px with one, %d px with three\n", empty.height, one.height,
              three.height);
  CHECK(three.height == one.height && three.rows == one.rows);

  // In order, numbered, the active document checked.
  const auto entries = documents_menu->actions();
  CHECK(entries.size() == 3);
  if (entries.size() != 3) {
    return;
  }
  const char* const titles[] = {"Portrait", "Landscape", "Poster"};
  for (int index = 0; index < 3; ++index) {
    CHECK(entries[index]->objectName() == QStringLiteral("windowDocument%1Action").arg(index + 1));
    CHECK(entries[index]->text().startsWith(
        QStringLiteral("&%1 %2").arg(index + 1).arg(QLatin1String(titles[index]))));
    CHECK(entries[index]->isCheckable() && entries[index]->isChecked() == (index == 2));
  }

  // The issue shot: the Window menu with Documents open beside its row.
  open_window_menu();
  window_menu->setActiveAction(documents_row);
  const QPoint beside(window_menu->width() - 4, window_menu->actionGeometry(documents_row).top());
  documents_menu->popup(window_menu->mapToGlobal(beside));
  QApplication::processEvents();
  {
    const QImage outer = window_menu->grab().toImage();
    const QImage inner = documents_menu->grab().toImage();
    const qreal ratio = outer.devicePixelRatio();
    const QSize size(beside.x() + documents_menu->width(),
                     std::max(window_menu->height(), beside.y() + documents_menu->height()));
    QImage shot(size * ratio, QImage::Format_ARGB32_Premultiplied);
    shot.setDevicePixelRatio(ratio);
    shot.fill(Qt::transparent);
    {
      QPainter painter(&shot);
      painter.drawImage(QPoint(0, 0), outer);
      painter.drawImage(beside, inner);
    }
    save_image_artifact("ui_issue_879_window_documents_menu", shot);
  }
  close_menus();

  // Picking an entry switches to that document, and the check mark follows. Every opening of
  // the Window menu builds the entries anew, so the ones read above are gone by now.
  CHECK(documents_menu->actions().size() == 3);
  documents_menu->actions().front()->trigger();
  QApplication::processEvents();
  CHECK(Access::active_session_title(window) == QStringLiteral("Portrait"));
  measure();
  CHECK(documents_menu->actions().size() == 3);
  CHECK(documents_menu->actions()[0]->isChecked() && !documents_menu->actions()[2]->isChecked());

#ifndef Q_OS_MACOS
  // From the keyboard, D opens the submenu and the document's number picks it (macOS menus
  // have no mnemonics).
  open_window_menu();
  CHECK(window_menu->windowHandle() != nullptr);
  QTest::keyClick(window_menu->windowHandle(), Qt::Key_D);
  CHECK(process_events_until([&] { return documents_menu->isVisible(); }));
  if (documents_menu->isVisible() && documents_menu->windowHandle() != nullptr) {
    QTest::keyClick(documents_menu->windowHandle(), Qt::Key_2);
    QApplication::processEvents();
    CHECK(Access::active_session_title(window) == QStringLiteral("Landscape"));
  }
  CHECK(!window_menu->isVisible() && !documents_menu->isVisible());
  close_menus();
#endif

  // Search Commands adds the open documents as rows of their own (show_command_search), so its
  // walk through the menus leaves the submenu's entries out.
  for (const auto& entry : patchy::ui::collect_search_commands(window.menuBar(), window.hotkey_registry(), true)) {
    CHECK(entry.action == nullptr || !documents_menu->actions().contains(entry.action.data()));
  }

  for (int number = 4; number <= 12; ++number) {
    add_document(QStringLiteral("Page %1").arg(number));
  }
  const auto twelve = measure();
  CHECK(documents_menu->actions().size() == 12);
  CHECK(twelve.height == one.height && twelve.rows == one.rows);

  // Closing the last document takes the row and its separator away again.
  require_action(window, "fileCloseAllAction")->trigger();
  QApplication::processEvents();
  const auto closed = check_hidden_without_documents();
  CHECK(closed.height == empty.height && closed.rows == empty.rows);
}

// Image > Animation Preview toggles the same window as the Layers panel's film button
// (GitHub issue 512).
void ui_image_menu_opens_animation_preview() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* image_menu = window.findChild<QMenu*>(QStringLiteral("imageMenu"));
  auto* action = require_action(window, "imageAnimationPreviewAction");
  CHECK(image_menu != nullptr && action != nullptr);
  if (image_menu == nullptr || action == nullptr) {
    return;
  }
  CHECK(image_menu->actions().contains(action));
  CHECK(action->text().remove(QLatin1Char('&')) == QStringLiteral("Animation Preview"));
  CHECK(action->menuRole() == QAction::NoRole);
  CHECK(action->isEnabled());
  const auto preview = [&window] {
    auto* found = window.findChild<QDialog*>(QStringLiteral("animationPreviewWindow"));
    return found != nullptr && found->isVisible() ? found : nullptr;
  };
  CHECK(preview() == nullptr);
  action->trigger();
  QApplication::processEvents();
  CHECK(preview() != nullptr);
  // Captures for review: test-artifacts/ui_image_menu_animation_preview.png.
  image_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  save_widget_artifact("ui_image_menu_animation_preview", *image_menu);
  image_menu->hide();
  action->trigger();
  QApplication::processEvents();
  process_events_until([&preview] { return preview() == nullptr; });
  CHECK(preview() == nullptr);
  // With no document open it is off, like the film button.
  CHECK(patchy::ui::MainWindowTestAccess::close_document_tab(window, 0));
  QApplication::processEvents();
  CHECK(!action->isEnabled());
}

// Closing a panel and opening it again leaves every section at the column's full width,
// stacked in one column with nothing beside it. Under the old dock column a reopened dock
// could come back narrower, with the window background showing beside its title.
void ui_panel_close_and_reopen_keeps_full_width() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  const auto check_full_width = [&](const QString& context) {
    auto* splitter = column->splitter();
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      if (section->x() != 0 || section->width() != splitter->width()) {
        std::printf("%s: section %s at x %d width %d, column %d\n", qPrintable(context),
                    qPrintable(section->objectName()), section->x(), section->width(), splitter->width());
      }
      CHECK(section->x() == 0);
      CHECK(section->width() == splitter->width());
    }
  };
  for (const auto& id : column->panel_ids()) {
    patchy::ui::MainWindowTestAccess::show_panel(window, id);
    QApplication::processEvents();
    column->set_panel_visible(id, false);
    QApplication::processEvents();
    check_full_width(QStringLiteral("closed ") + id);
    patchy::ui::MainWindowTestAccess::show_panel(window, id);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(column->panel_visible(id) && column->panel_in_front(id) && column->panel_expanded(id));
    check_full_width(QStringLiteral("reopened ") + id);
  }
  save_widget_artifact("ui_panel_close_and_reopen_keeps_full_width", *column);
}

// Seth's case: expanding a panel and collapsing it again (or closing it) must hand its
// height back to the other panels at once, never leave a band between the title rows.
void ui_panel_collapse_and_close_leave_no_gap() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  auto* splitter = column->splitter();
  const auto check_filled = [&](const QString& context) {
    QApplication::processEvents();
    QApplication::processEvents();
    int expected_top = 0;
    int last_bottom = -1;
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      if (section->y() != expected_top) {
        std::printf("%s: section %s at y %d, expected %d\n", qPrintable(context),
                    qPrintable(section->objectName()), section->y(), expected_top);
      }
      CHECK(section->y() == expected_top);
      expected_top = section->geometry().bottom() + 1 + splitter->handleWidth();
      last_bottom = section->geometry().bottom();
    }
    if (last_bottom != splitter->height() - 1) {
      std::printf("%s: last section ends at %d, column height %d\n", qPrintable(context), last_bottom,
                  splitter->height());
    }
    CHECK(last_bottom == splitter->height() - 1);
  };
  check_filled(QStringLiteral("start"));
  for (const auto& id : {QStringLiteral("propertiesDock"), QStringLiteral("historyDock"),
                         QStringLiteral("infoDock"), QStringLiteral("colorDock"), QStringLiteral("paletteDock")}) {
    auto* toggle = column->collapse_button(id);
    CHECK(toggle != nullptr);
    if (toggle == nullptr) {
      continue;
    }
    if (column->panel_expanded(id)) {
      toggle->click();
      check_filled(QStringLiteral("collapsed ") + id);
    }
    toggle->click();
    CHECK(column->panel_expanded(id));
    check_filled(QStringLiteral("expanded ") + id);
    toggle->click();
    CHECK(!column->panel_expanded(id));
    check_filled(QStringLiteral("collapsed again ") + id);
    toggle->click();
    column->set_panel_visible(id, false);
    check_filled(QStringLiteral("closed expanded ") + id);
    patchy::ui::MainWindowTestAccess::show_panel(window, id);
    check_filled(QStringLiteral("reopened ") + id);
    column->collapse_button(id)->click();
    check_filled(QStringLiteral("collapsed after reopen ") + id);
  }
  save_widget_artifact("ui_panel_collapse_and_close_leave_no_gap", *column);
}

// A short window never lets one right-column section paint over the next: with no
// document open (the Home screen) a short window squeezed the Layers group below its
// content, and the Properties title row covered the Layers footer buttons (local
// issue 016): at 1044 px the Options bar wraps onto a second row, and its QSS
// min-height hid that row from the window's minimum. Each section keeps its own
// content's minimum, and the footer stays above the next section, at every height the
// window takes, with sections open or not. The screen is tall enough for the column:
// on a screen too short for it the fit takes a section under its content as a last
// resort, which macOS's taller fonts reach on the 800 px offscreen screen.
void ui_panel_column_short_window_keeps_sections_apart() {
  for (const bool with_document : {false, true}) {
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::set_available_window_height(window, 1200);
    if (with_document) {
      show_window(window);
    } else {
      // The Home Screen hides the column (GitHub issue 750 follow-up): it first shows with the
      // first document, and must lay its sections out then as at a window's first show.
      show_window_empty(window);
      CHECK(patchy::ui::MainWindowTestAccess::panel_column(window)->isHidden());
      patchy::ui::MainWindowTestAccess::create_default_document(window);
      QApplication::processEvents();
    }
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    CHECK(column != nullptr);
    if (column == nullptr) {
      return;
    }
    auto* splitter = column->splitter();
    auto* footer_button = window.findChild<QWidget*>(QStringLiteral("layerDeleteButton"));
    CHECK(footer_button != nullptr);
    const auto check_apart = [&](const QString& context) {
      QApplication::processEvents();
      QApplication::processEvents();
      int previous_bottom = -1;
      QWidget* layers_section = nullptr;
      QWidget* below_layers = nullptr;
      for (int index = 0; index < splitter->count(); ++index) {
        auto* section = splitter->widget(index);
        if (section->isHidden()) {
          continue;
        }
        if (layers_section != nullptr && below_layers == nullptr) {
          below_layers = section;
        }
        if (footer_button != nullptr && section->isAncestorOf(footer_button)) {
          layers_section = section;
        }
        const int top = section->mapTo(splitter, QPoint(0, 0)).y();
        const int content_minimum = section->layout() != nullptr ? section->layout()->minimumSize().height() : 0;
        if (top <= previous_bottom || section->height() < content_minimum) {
          const auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
          std::printf("%s (window %dx%d, minimum %d, column %d of minimum %d, Options bar %d): section %s at y %d "
                      "height %d, content minimum %d, explicit minimum %d, previous bottom %d\n",
                      qPrintable(context), window.width(), window.height(), window.minimumHeight(), column->height(),
                      column->minimumSizeHint().height(), options_bar != nullptr ? options_bar->height() : -1,
                      qPrintable(section->objectName()), top, section->height(), content_minimum,
                      section->minimumHeight(), previous_bottom);        }
        CHECK(top > previous_bottom);
        CHECK(section->height() >= content_minimum);
        previous_bottom = top + section->height() - 1;
      }
      CHECK(previous_bottom <= splitter->height() - 1);
      // The window's minimum holds the column's minimum under the chrome as it is laid out,
      // the Options bar wrapped onto a second row included.
      const int needed = window.height() - column->height() + column->minimumSizeHint().height();
      if (window.minimumHeight() < needed) {
        std::printf("%s: window minimum %d, needed %d\n", qPrintable(context), window.minimumHeight(), needed);
      }
      CHECK(window.minimumHeight() >= needed);
      CHECK(layers_section != nullptr);
      if (footer_button != nullptr && layers_section != nullptr) {
        const int footer_bottom = footer_button->mapTo(splitter, QPoint(0, footer_button->height() - 1)).y();
        const int layers_bottom = layers_section->mapTo(splitter, QPoint(0, layers_section->height() - 1)).y();
        const int next_top = below_layers != nullptr ? below_layers->mapTo(splitter, QPoint(0, 0)).y()
                                                     : splitter->height();
        if (footer_bottom > layers_bottom || footer_bottom >= next_top) {
          std::printf("%s (window %dx%d): footer bottom %d, Layers section bottom %d, next section top %d\n",
                      qPrintable(context), window.width(), window.height(), footer_bottom, layers_bottom, next_top);
        }
        CHECK(footer_bottom <= layers_bottom);
        CHECK(footer_bottom < next_top);
      }
    };
    const auto sweep = [&](const QString& context) {
      for (int height = 780; height >= 360; height -= 20) {
        window.resize(1044, height);
        check_apart(QStringLiteral("%1, asked %2").arg(context).arg(height));
      }
      window.resize(1044, 738);
      check_apart(context + QStringLiteral(", 738"));
    };
    const QString prefix = with_document ? QStringLiteral("document") : QStringLiteral("home");
    if (!with_document) {
      // The reported layout: the Home screen at 1044x738 with Info open.
      auto* info_toggle = column->collapse_button(QStringLiteral("infoDock"));
      CHECK(info_toggle != nullptr);
      if (info_toggle != nullptr) {
        info_toggle->click();
        window.resize(1044, 738);
        QApplication::processEvents();
        QApplication::processEvents();
        save_widget_artifact("ui_panel_column_short_window_keeps_sections_apart", window);
        check_apart(QStringLiteral("home + infoDock, reported size"));
        info_toggle->click();
      }
    }
    sweep(prefix);
    for (const auto& id : {QStringLiteral("infoDock"), QStringLiteral("propertiesDock"), QStringLiteral("historyDock")}) {
      auto* toggle = column->collapse_button(id);
      CHECK(toggle != nullptr);
      if (toggle == nullptr || column->panel_expanded(id)) {
        continue;
      }
      toggle->click();
      sweep(prefix + QStringLiteral(" + ") + id);
    }
  }
}

// With every section collapsed the title rows stack from the top of the column, the
// spare height below them; expanding a section fills the column again (GitHub issue 391).
void ui_panel_all_collapsed_stack_at_top() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  auto* splitter = column->splitter();
  // Checks the shown sections sit one under the next from y 0 of the column and returns
  // the bottom edge of the last one, in column coordinates.
  const auto check_stacked = [&](const QString& context) {
    QApplication::processEvents();
    QApplication::processEvents();
    int expected_top = 0;
    int last_bottom = -1;
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      const int top = section->mapTo(column, QPoint(0, 0)).y();
      if (top != expected_top) {
        std::printf("%s: section %s at y %d, expected %d\n", qPrintable(context),
                    qPrintable(section->objectName()), top, expected_top);
      }
      CHECK(top == expected_top);
      expected_top = top + section->height() + splitter->handleWidth();
      last_bottom = top + section->height() - 1;
    }
    return last_bottom;
  };
  // One panel per section: the group's front tab and every other open panel.
  QStringList sections;
  for (const auto& id : column->panel_ids()) {
    if (column->panel_visible(id) && column->panel_in_front(id)) {
      sections.append(id);
      if (column->panel_expanded(id)) {
        column->collapse_button(id)->click();
      }
    }
  }
  CHECK(sections.size() >= 3);
  for (const auto& id : sections) {
    CHECK(!column->panel_expanded(id));
  }
  QApplication::processEvents();
  QApplication::processEvents();
  save_widget_artifact("ui_panel_all_collapsed_stack_at_top", window);
  const int collapsed_bottom = check_stacked(QStringLiteral("all collapsed"));
  if (collapsed_bottom >= column->height() - 1) {
    std::printf("all collapsed: title rows end at %d, column height %d\n", collapsed_bottom, column->height());
  }
  CHECK(collapsed_bottom < column->height() - 1);
  for (const auto& id : sections) {
    column->collapse_button(id)->click();
    CHECK(column->panel_expanded(id));
    const int bottom = check_stacked(QStringLiteral("expanded ") + id);
    // A section with a maximum (Properties, Color) can leave the column short; then the
    // rows still stack from the top, and the splitter stands at its maximum.
    const int expected_bottom = std::min(column->height(), splitter->maximumHeight()) - 1;
    if (bottom != expected_bottom) {
      std::printf("expanded %s: last section ends at %d, expected %d (column height %d)\n", qPrintable(id),
                  bottom, expected_bottom, column->height());
    }
    CHECK(bottom == expected_bottom);
    column->collapse_button(id)->click();
    CHECK(!column->panel_expanded(id));
    CHECK(check_stacked(QStringLiteral("collapsed again ") + id) == collapsed_bottom);
  }
}

// Dragging a title row up or down moves its section in the column (the tab group by its
// title row or its tab bar); a drop line shows where it lands, Escape cancels, and the
// moved sections keep the column filled.
void ui_panel_title_drag_reorders_sections() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  auto* splitter = column->splitter();
  // The first-launch column: the Color and Palette group, the Layers group, then Properties,
  // Info and History, and the closed Assets and Glyphs panels as the last sections.
  const QStringList defaults = {QStringLiteral("colorDock"),      QStringLiteral("layersDock"),
                                QStringLiteral("propertiesDock"), QStringLiteral("infoDock"),
                                QStringLiteral("historyDock"),    QStringLiteral("assetsDock"),
                                QStringLiteral("glyphsDock")};
  CHECK(column->section_order() == defaults);
  const auto check_filled = [&](const char* context) {
    int expected_top = 0;
    int last_bottom = -1;
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      if (section->y() != expected_top) {
        std::printf("%s: section %s at y %d, expected %d\n", context, qPrintable(section->objectName()), section->y(),
                    expected_top);
      }
      CHECK(section->y() == expected_top);
      expected_top = section->geometry().bottom() + 1 + splitter->handleWidth();
      last_bottom = section->geometry().bottom();
    }
    CHECK(last_bottom == splitter->height() - 1);
  };
  const auto header_of = [&window](const char* prefix) {
    return window.findChild<QWidget*>(QLatin1String(prefix) + QStringLiteral("DockTitle"));
  };
  // Presses `handle` at `from`, crosses the drag distance, then moves to the column point
  // `to` (and releases unless told not to).
  const auto drag = [&](QWidget* handle, QPoint from, QPoint column_to, bool release) {
    send_mouse(*handle, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*handle, QEvent::MouseMove, from + QPoint(0, QApplication::startDragDistance() + 2), Qt::NoButton,
               Qt::LeftButton);
    const auto to = handle->mapFromGlobal(column->mapToGlobal(column_to));
    send_mouse(*handle, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    if (release) {
      send_mouse(*handle, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      QApplication::processEvents();
    }
  };

  // Info dragged by its title text (which passes the mouse up to the row, as a real click
  // does) above the top section: Info moves to the top, keeping its height.
  auto* info_header = column->title_label(QStringLiteral("infoDock"));
  CHECK(info_header != nullptr);
  const auto info_height = column->section_widget(QStringLiteral("infoDock"))->height();
  drag(info_header, QPoint(40, info_header->height() / 2), QPoint(20, 2), false);
  auto* indicator = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
  CHECK(indicator != nullptr && indicator->isVisible());
  if (indicator != nullptr) {
    if (indicator->y() > 2) {
      std::printf("drop line at y %d, height %d, first section at y %d\n", indicator->y(), indicator->height(),
                  splitter->widget(0)->mapTo(column, QPoint(0, 0)).y());
    }
    CHECK(indicator->y() <= 2);
  }
  save_widget_artifact("ui_panel_title_drag_reorders_sections_drop_line", *column);
  send_mouse(*info_header, QEvent::MouseButtonRelease, info_header->mapFromGlobal(column->mapToGlobal(QPoint(20, 2))),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(!indicator->isVisible());
  CHECK(column->section_order() == (QStringList{QStringLiteral("infoDock"), QStringLiteral("colorDock"),
                                                QStringLiteral("layersDock"), QStringLiteral("propertiesDock"),
                                                QStringLiteral("historyDock"), QStringLiteral("assetsDock"),
                                                QStringLiteral("glyphsDock")}));
  CHECK(splitter->widget(0)->objectName() == QStringLiteral("infoDock"));
  CHECK(column->section_widget(QStringLiteral("infoDock"))->height() == info_height);
  check_filled("info to top");

  // Escape cancels a drag: nothing moves.
  auto* properties_header = header_of("properties");
  const auto before_escape = column->section_order();
  drag(properties_header, QPoint(40, properties_header->height() / 2), QPoint(20, column->height() - 2), false);
  CHECK(indicator->isVisible());
  QTest::keyClick(&window, Qt::Key_Escape);
  CHECK(!indicator->isVisible());
  send_mouse(*properties_header, QEvent::MouseButtonRelease, QPoint(40, 4), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(column->section_order() == before_escape);

  // A plain click on a title row moves nothing (it expands the collapsed section, GitHub
  // issue 335).
  send_mouse(*properties_header, QEvent::MouseButtonPress, QPoint(40, 4), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*properties_header, QEvent::MouseButtonRelease, QPoint(40, 4), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(column->section_order() == before_escape);
  CHECK(column->panel_expanded(QStringLiteral("propertiesDock")));

  // The tab group dragged by its tab bar, beside the tabs, to the bottom (a drag from a tab
  // carries that tab instead).
  auto* tabs = column->tab_bar(QStringLiteral("layersDock"));
  CHECK(tabs != nullptr);
  // Midway between the last tab and the bar's end, clear of the window's resize edge.
  const auto last_tab = tabs->tabRect(tabs->count() - 1);
  const QPoint beside_tabs((last_tab.right() + tabs->width()) / 2, tabs->height() / 2);
  CHECK(tabs->width() == column->section_widget(QStringLiteral("layersDock"))->width());
  CHECK(tabs->tabAt(beside_tabs) < 0);
  drag(tabs, beside_tabs, QPoint(20, column->height() - 2), true);
  // The last section on screen: the closed Assets and Glyphs panels keep their place after it.
  {
    auto shown_order = column->section_order();
    shown_order.removeAll(QStringLiteral("assetsDock"));
    shown_order.removeAll(QStringLiteral("glyphsDock"));
    CHECK(shown_order.last() == QStringLiteral("layersDock"));
    QWidget* last_shown = nullptr;
    for (int index = 0; index < splitter->count(); ++index) {
      if (splitter->widget(index)->isVisible()) {
        last_shown = splitter->widget(index);
      }
    }
    CHECK(last_shown != nullptr && last_shown->objectName() == QStringLiteral("panelTabGroup"));
  }
  CHECK(column->section_panel_ids(QStringLiteral("layersDock")).size() == 3);
  CHECK(column->panel_in_front(QStringLiteral("layersDock")));
  check_filled("group to bottom");

  // move_section and set_section_order do the same without a mouse.
  column->move_section(QStringLiteral("historyDock"), 0);
  CHECK(column->section_order().first() == QStringLiteral("historyDock"));
  column->set_section_order(defaults);
  QApplication::processEvents();
  CHECK(column->section_order() == defaults);
  check_filled("defaults again");
}

// Dragging a tab sideways in the group's tab bar reorders the tabs; the stack's pages, the
// tab texts and every per-tab state follow, a drop line shows where the tab lands, Escape
// cancels, and nothing floats or leaves the bar.
void ui_panel_tab_drag_reorders_tabs() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  const auto paths = QStringLiteral("pathsDock");
  auto* tabs = column->tab_bar(layers);
  auto* stack = column->section_widget(layers)->findChild<QStackedWidget*>();
  CHECK(tabs != nullptr && stack != nullptr);
  if (tabs == nullptr || stack == nullptr) {
    return;
  }
  CHECK(column->section_panel_ids(layers) == (QStringList{layers, channels, paths}));
  int changes = 0;
  QObject::connect(column, &patchy::ui::PanelColumn::tab_groups_changed, column, [&changes] { ++changes; });
  const auto top_level_count = QApplication::topLevelWidgets().size();
  // The tabs, the stack and the pages keep one index per panel.
  const auto check_in_step = [&](const QStringList& expected, const char* context) {
    const auto ids = column->section_panel_ids(layers);
    bool ok = ids == expected && tabs->count() == expected.size() && stack->count() == expected.size();
    for (int index = 0; ok && index < expected.size(); ++index) {
      ok = stack->widget(index) == column->panel_page(expected[index]) &&
           tabs->tabText(index) == column->title_label(expected[index])->text() &&
           tabs->isTabVisible(index) == column->panel_visible(expected[index]);
    }
    ok = ok && stack->currentIndex() == tabs->currentIndex();
    if (!ok) {
      std::printf("%s: tabs %s, expected %s\n", context, qPrintable(ids.join(QLatin1Char(','))),
                  qPrintable(expected.join(QLatin1Char(','))));
    }
    CHECK(ok);
  };
  // Presses tab `index`, crosses the drag distance sideways (with a little vertical
  // jitter), then moves to the bar point `to` and releases unless told not to.
  const auto drag_tab = [&](int index, QPoint to, bool release) {
    const auto from = tabs->tabRect(index).center();
    const int distance = QApplication::startDragDistance() + 2;
    const int step = to.x() >= from.x() ? distance : -distance;
    send_mouse(*tabs, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*tabs, QEvent::MouseMove, from + QPoint(step, 1), Qt::NoButton, Qt::LeftButton);
    send_mouse(*tabs, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    if (release) {
      send_mouse(*tabs, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
    }
  };
  const auto section_order_before = column->section_order();

  // Layers dragged past the middle of Paths lands last; it was pressed, so it is in front.
  const auto paths_rect = tabs->tabRect(2);
  const QPoint past_paths(paths_rect.right() - 2, paths_rect.center().y());
  drag_tab(0, past_paths, false);
  auto* indicator = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
  CHECK(indicator != nullptr && indicator->isVisible());
  if (indicator != nullptr) {
    // A vertical line at the last tab's trailing edge, as tall as the bar.
    const auto edge = tabs->mapTo(column, QPoint(paths_rect.right() + 1, 0));
    const bool placed = std::abs(indicator->geometry().center().x() - edge.x()) <= 2 &&
                        indicator->height() == tabs->height() && indicator->y() == edge.y();
    if (!placed) {
      std::printf("tab drop line at %d,%d %dx%d, tab edge at %d,%d\n", indicator->x(), indicator->y(),
                  indicator->width(), indicator->height(), edge.x(), edge.y());
    }
    CHECK(placed);
  }
  save_widget_artifact("ui_panel_tab_drag_reorders_tabs_drop_line", *column);
  send_mouse(*tabs, QEvent::MouseButtonRelease, past_paths, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(indicator == nullptr || !indicator->isVisible());
  check_in_step({channels, paths, layers}, "layers to the end");
  CHECK(column->panel_in_front(layers));
  CHECK(stack->currentWidget() == column->panel_page(layers));
  CHECK(changes == 1);
  CHECK(QApplication::overrideCursor() == nullptr);
  // The section stays where it was; only its name follows its first tab.
  auto renamed_order = section_order_before;
  renamed_order[renamed_order.indexOf(layers)] = channels;
  CHECK(column->section_order() == renamed_order);
  CHECK(QApplication::topLevelWidgets().size() == top_level_count);
  save_widget_artifact("ui_panel_tab_drag_reorders_tabs_after", *column);

  // Paths dragged left of the first tab's middle lands first.
  drag_tab(1, QPoint(tabs->tabRect(0).left() + 2, tabs->tabRect(0).center().y()), true);
  check_in_step({paths, channels, layers}, "paths to the front");
  CHECK(column->panel_in_front(paths));
  CHECK(changes == 2);

  // A drop beside the tab's own place changes nothing and shows no line.
  const auto channels_rect = tabs->tabRect(1);
  const QPoint inside_channels(channels_rect.right() - 2, channels_rect.center().y());
  drag_tab(1, inside_channels, false);
  CHECK(indicator == nullptr || !indicator->isVisible());
  send_mouse(*tabs, QEvent::MouseButtonRelease, inside_channels, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  check_in_step({paths, channels, layers}, "drop in place");
  CHECK(changes == 2);

  // Escape cancels a tab drag.
  drag_tab(0, QPoint(tabs->tabRect(2).right() - 2, tabs->tabRect(2).center().y()), false);
  CHECK(indicator != nullptr && indicator->isVisible());
  QTest::keyClick(&window, Qt::Key_Escape);
  CHECK(indicator == nullptr || !indicator->isVisible());
  send_mouse(*tabs, QEvent::MouseButtonRelease, tabs->tabRect(2).center(), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  check_in_step({paths, channels, layers}, "escape");
  CHECK(QApplication::overrideCursor() == nullptr);

  // Closing a tab after a move hides that tab, not the one that used to sit at its index.
  column->set_panel_visible(channels, false);
  check_in_step({paths, channels, layers}, "channels closed");
  CHECK(!tabs->isTabVisible(1));
  // A drop with only a closed tab between changes nothing either.
  column->bring_to_front(paths);
  const auto layers_rect = tabs->tabRect(2);
  drag_tab(0, QPoint(layers_rect.left() + 2, layers_rect.center().y()), true);
  check_in_step({paths, channels, layers}, "past a closed tab");
  CHECK(changes == 2);
  column->set_panel_visible(channels, true);
  check_in_step({paths, channels, layers}, "channels reopened");
  CHECK(column->panel_in_front(channels));

  // move_tab and set_tab_order do the same without a mouse.
  column->move_tab(layers, 0);
  check_in_step({layers, paths, channels}, "move_tab");
  column->set_tab_order({layers, channels, paths});
  check_in_step({layers, channels, paths}, "set_tab_order");
  CHECK(column->section_order() == section_order_before);
  CHECK(changes == 4);
  // Tab texts follow a language rebind by panel, not by the old index.
  column->refresh_tab_titles();
  check_in_step({layers, channels, paths}, "titles refreshed");

  // The Color and Palette group starts at the very top, so its tab bar covers the edge band
  // that drops above a section. A tab dragged up past the column's top edge comes out above
  // the group; just above the bar it still only changes places.
  const auto color = QStringLiteral("colorDock");
  const auto palette = QStringLiteral("paletteDock");
  auto* top_tabs = column->tab_bar(color);
  CHECK(top_tabs != nullptr && column->section_order().first() == color);
  if (top_tabs != nullptr) {
    const auto palette_tab = top_tabs->tabRect(1).center();
    const auto just_above = top_tabs->mapFromGlobal(column->mapToGlobal(QPoint(palette_tab.x(), -3)));
    const auto well_above = top_tabs->mapFromGlobal(column->mapToGlobal(QPoint(palette_tab.x(), -20)));
    send_mouse(*top_tabs, QEvent::MouseButtonPress, palette_tab, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*top_tabs, QEvent::MouseMove, palette_tab + QPoint(QApplication::startDragDistance() + 2, 0),
               Qt::NoButton, Qt::LeftButton);
    send_mouse(*top_tabs, QEvent::MouseMove, just_above, Qt::NoButton, Qt::LeftButton);
    auto* line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
    CHECK(line == nullptr || !line->isVisible());
    send_mouse(*top_tabs, QEvent::MouseMove, well_above, Qt::NoButton, Qt::LeftButton);
    line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
    CHECK(line != nullptr && line->isVisible() && line->width() > line->height() && line->y() <= 2);
    send_mouse(*top_tabs, QEvent::MouseButtonRelease, well_above, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  CHECK(column->section_order().value(0) == palette);
  CHECK(column->section_order().value(1) == color);
  CHECK(!column->in_tab_group(palette) && !column->in_tab_group(color));
}

// Dropping a panel's title row on another panel's title row or tab bar makes them one tab
// group; a tab dragged out between sections is a section of its own again; a group dragged
// onto a panel brings all its tabs. A translucent copy of the dragged header follows the
// pointer inside the window, and nothing floats.
void ui_panel_drag_onto_header_merges_into_tabs() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  auto* splitter = column->splitter();
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  const auto paths = QStringLiteral("pathsDock");
  const auto history = QStringLiteral("historyDock");
  const auto properties = QStringLiteral("propertiesDock");
  const auto info = QStringLiteral("infoDock");
  const auto color = QStringLiteral("colorDock");
  const auto palette = QStringLiteral("paletteDock");
  const auto visible_windows = [] {
    int count = 0;
    for (const auto* widget : QApplication::topLevelWidgets()) {
      count += widget->isVisible() ? 1 : 0;
    }
    return count;
  };
  // Color, Palette and the Layers group all end up expanded at once below: give them the
  // height the 780 px test window lacks (screen fitting has its own tests).
  window.resize(window.width(), 1000);
  QApplication::processEvents();
  // Start from Color and Palette apart and collapsed, under the Layers group.
  column->set_tab_groups({{layers, channels, paths}});
  column->set_section_order({layers, history, properties, info, color, palette});
  for (const auto& id : {history, properties, info, color, palette}) {
    column->set_panel_expanded(id, false);
  }
  QApplication::processEvents();
  QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  const auto windows_before = visible_windows();
  const auto check_filled = [&](const char* context) {
    int expected_top = 0;
    int last_bottom = -1;
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      if (section->y() != expected_top) {
        std::printf("%s: section %s at y %d, expected %d\n", context, qPrintable(section->objectName()), section->y(),
                    expected_top);
      }
      CHECK(section->y() == expected_top);
      expected_top = section->geometry().bottom() + 1 + splitter->handleWidth();
      last_bottom = section->geometry().bottom();
    }
    CHECK(last_bottom == splitter->height() - 1);
  };
  // Presses `handle` at `from`, crosses the drag distance (sideways or down), moves to the
  // column point `to`, and releases unless told not to.
  const auto drag = [&](QWidget* handle, QPoint from, QPoint column_to, bool sideways, bool release) {
    const int distance = QApplication::startDragDistance() + 2;
    send_mouse(*handle, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*handle, QEvent::MouseMove, from + (sideways ? QPoint(distance, 0) : QPoint(0, distance)), Qt::NoButton,
               Qt::LeftButton);
    const auto to = handle->mapFromGlobal(column->mapToGlobal(column_to));
    send_mouse(*handle, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    if (release) {
      send_mouse(*handle, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      QApplication::processEvents();
    }
  };
  const auto header_middle = [&](const QString& id) {
    auto* header = column->title_label(id)->parentWidget();
    return header->mapTo(column, header->rect().center());
  };
  const auto label_point = [&](const QString& id) { return QPoint(30, column->title_label(id)->height() / 2); };
  const auto section_count = splitter->count();

  // Color's title row onto Palette's: the merge frame outlines Palette's header and the
  // ghost of Color's title row sits under the pointer.
  const auto onto_palette = header_middle(palette);
  drag(column->title_label(color), label_point(color), onto_palette, false, false);
  auto* frame = column->findChild<QWidget*>(QStringLiteral("panelMergeIndicator"));
  auto* ghost = window.findChild<QWidget*>(QStringLiteral("panelDragGhost"));
  CHECK(frame != nullptr && frame->isVisible() && frame->geometry().contains(onto_palette));
  CHECK(ghost != nullptr && ghost->isVisible() && !ghost->isWindow() && ghost->parentWidget() == &window);
  if (ghost != nullptr) {
    const auto pointer = column->mapTo(&window, onto_palette);
    if (!ghost->geometry().contains(pointer)) {
      std::printf("ghost at %d,%d %dx%d, pointer at %d,%d\n", ghost->x(), ghost->y(), ghost->width(), ghost->height(),
                  pointer.x(), pointer.y());
    }
    CHECK(ghost->geometry().contains(pointer));
    CHECK(ghost->height() == column->title_label(color)->parentWidget()->height());
    CHECK(ghost->testAttribute(Qt::WA_TransparentForMouseEvents));
    // Half transparent all over: the theme's opaque widget background must not paint under
    // the copy, or it hides what the drag passes over.
    QImage rendered(ghost->size(), QImage::Format_ARGB32);
    rendered.fill(Qt::transparent);
    ghost->render(&rendered);
    int most_opaque = 0;
    for (int y = 0; y < rendered.height(); ++y) {
      for (int x = 0; x < rendered.width(); ++x) {
        most_opaque = std::max(most_opaque, qAlpha(rendered.pixel(x, y)));
      }
    }
    if (most_opaque == 0 || most_opaque > 140) {
      std::printf("ghost alpha at most %d\n", most_opaque);
    }
    CHECK(most_opaque > 0 && most_opaque <= 140);
  }
  CHECK(visible_windows() == windows_before);
  save_widget_artifact("ui_panel_drag_onto_header_merges_into_tabs_ghost", window);
  send_mouse(*column->title_label(color),
             QEvent::MouseButtonRelease, column->title_label(color)->mapFromGlobal(column->mapToGlobal(onto_palette)),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(frame == nullptr || !frame->isVisible());
  CHECK(ghost == nullptr || !ghost->isVisible());
  CHECK(column->section_panel_ids(palette) == (QStringList{palette, color}));
  CHECK(column->panel_in_front(color));
  CHECK(!column->panel_expanded(color));  // Palette's section was collapsed
  CHECK(splitter->count() == section_count - 1);
  auto* palette_tabs = column->tab_bar(palette);
  CHECK(palette_tabs != nullptr && palette_tabs->objectName() == QStringLiteral("panelTabGroupTabBar"));
  if (palette_tabs != nullptr) {
    CHECK(palette_tabs->tabText(0) == column->title_label(palette)->text());
    CHECK(palette_tabs->tabText(1) == column->title_label(color)->text());
  }
  CHECK(column->section_widget(palette)->objectName() == QStringLiteral("panelTabGroup"));
  CHECK(column->tab_groups() == (QList<QStringList>{{layers, channels, paths}, {palette, color}}));
  CHECK(visible_windows() == windows_before);
  check_filled("color onto palette");
  // The new group expands as one, Color's page in front.
  column->set_panel_expanded(palette, true);
  QApplication::processEvents();
  CHECK(column->panel_expanded(color));
  auto* palette_stack = column->section_widget(palette)->findChild<QStackedWidget*>();
  CHECK(palette_stack != nullptr && palette_stack->currentWidget() == column->panel_page(color));
  CHECK(column->panel_page(color)->isVisible());
  check_filled("palette group expanded");
  // The joined page fills the group's stack: it drops the limits its collapsed section had.
  CHECK(column->panel_page(color)->height() == palette_stack->height());
  CHECK(column->title_label(color)->parentWidget()->height() == column->title_label(palette)->parentWidget()->height());
  save_widget_artifact("ui_panel_drag_onto_header_merges_into_tabs_group", *column);

  // Color's tab dragged sideways, then out onto the divider above Properties: a section of
  // its own there, expanded like the group it left, and Palette is a plain section again.
  if (palette_tabs != nullptr) {
    auto* properties_section = column->section_widget(properties);
    const QPoint above_properties(20, properties_section->mapTo(column, QPoint(0, 0)).y() - 2);
    drag(palette_tabs, palette_tabs->tabRect(1).center(), above_properties, true, false);
    auto* line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
    CHECK(line != nullptr && line->isVisible() && line->width() > line->height());
    CHECK(ghost != nullptr && ghost->isVisible() && ghost->size() == palette_tabs->tabRect(1).size());
    send_mouse(*palette_tabs, QEvent::MouseButtonRelease,
               palette_tabs->mapFromGlobal(column->mapToGlobal(above_properties)), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  const auto order = column->section_order();
  CHECK(order.indexOf(color) >= 0 && order.indexOf(color) == order.indexOf(properties) - 1);
  CHECK(!column->in_tab_group(color) && !column->in_tab_group(palette));
  CHECK(column->tab_bar(palette) == nullptr);
  CHECK(column->section_widget(color)->objectName() == color);
  CHECK(column->section_widget(palette)->objectName() == palette);
  CHECK(column->panel_expanded(color) && column->panel_expanded(palette));
  CHECK(column->panel_visible(color) && column->section_widget(color)->isVisible());
  CHECK(splitter->count() == section_count);
  check_filled("color separated");

  // History onto the Layers group's tab bar, just before Channels: it joins there, in front,
  // and the group still takes the spare height.
  auto* layer_tabs = column->tab_bar(layers);
  CHECK(layer_tabs != nullptr);
  if (layer_tabs != nullptr) {
    const auto before_channels = layer_tabs->mapTo(
        column, QPoint(layer_tabs->tabRect(1).left() + 2, layer_tabs->tabRect(1).center().y()));
    drag(column->title_label(history), label_point(history), before_channels, false, false);
    auto* line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
    CHECK(frame != nullptr && frame->isVisible());
    CHECK(line != nullptr && line->isVisible() && line->height() == layer_tabs->height());
    send_mouse(*column->title_label(history), QEvent::MouseButtonRelease,
               column->title_label(history)->mapFromGlobal(column->mapToGlobal(before_channels)), Qt::LeftButton,
               Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  CHECK(column->section_panel_ids(layers) == (QStringList{layers, history, channels, paths}));
  CHECK(column->panel_in_front(history));
  CHECK(column->panel_expanded(history));
  CHECK(column->section_widget(layers)->sizePolicy().verticalStretch() == 1);
  check_filled("history into layers");

  // A group dragged by its title row onto a panel brings every tab, its front one in front.
  column->merge_panel(color, palette);
  QApplication::processEvents();
  column->bring_to_front(palette);
  drag(column->title_label(palette), label_point(palette), header_middle(info), false, true);
  CHECK(column->section_panel_ids(info) == (QStringList{info, palette, color}));
  CHECK(column->panel_in_front(palette));
  check_filled("group onto info");

  // Dropped off the column (over the canvas), a tab or a section goes back where it was:
  // no line or outline shows there, and the release changes nothing.
  {
    const auto groups_before = column->tab_groups();
    const auto order_before = column->section_order();
    const QPoint on_canvas(-200, column->height() / 2);
    auto* info_tabs = column->tab_bar(info);
    CHECK(info_tabs != nullptr);
    if (info_tabs != nullptr) {
      drag(info_tabs, info_tabs->tabRect(1).center(), on_canvas, true, false);
      auto* line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
      CHECK(line == nullptr || !line->isVisible());
      CHECK(frame == nullptr || !frame->isVisible());
      CHECK(ghost != nullptr && ghost->isVisible());
      send_mouse(*info_tabs, QEvent::MouseButtonRelease, info_tabs->mapFromGlobal(column->mapToGlobal(on_canvas)),
                 Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      QApplication::processEvents();
    }
    drag(column->title_label(history), label_point(history), on_canvas, false, true);
    CHECK(column->tab_groups() == groups_before);
    CHECK(column->section_order() == order_before);
    CHECK(ghost == nullptr || !ghost->isVisible());
    CHECK(QApplication::overrideCursor() == nullptr);
  }

  // Escape cancels a merge drag.
  const auto groups_before_escape = column->tab_groups();
  drag(column->title_label(properties), label_point(properties), header_middle(info), false, false);
  CHECK(frame != nullptr && frame->isVisible());
  QTest::keyClick(&window, Qt::Key_Escape);
  CHECK(frame == nullptr || !frame->isVisible());
  CHECK(ghost == nullptr || !ghost->isVisible());
  send_mouse(*column->title_label(properties), QEvent::MouseButtonRelease, label_point(properties), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(column->tab_groups() == groups_before_escape);
  CHECK(QApplication::overrideCursor() == nullptr);

  // The first tab dragged straight down, below its own group: a section of its own just
  // under the group: a drag from a tab carries that tab, whichever way it goes.
  column->set_tab_groups({{layers, channels, paths}});
  column->set_section_order({layers, history, properties, info, color, palette});
  // Only the group expanded, so the separated Layers fits beside it.
  for (const auto& id : {history, properties, info, color, palette}) {
    column->set_panel_expanded(id, false);
  }
  QApplication::processEvents();
  if (auto* bar = column->tab_bar(layers); bar != nullptr) {
    auto* group = column->section_widget(layers);
    const QPoint below_group(20, group->mapTo(column, QPoint(0, group->height())).y() + 2);
    drag(bar, bar->tabRect(0).center(), below_group, false, false);
    auto* line = column->findChild<QWidget*>(QStringLiteral("panelDropIndicator"));
    CHECK(line != nullptr && line->isVisible() && line->width() > line->height());
    CHECK(ghost != nullptr && ghost->isVisible() && ghost->size() == bar->tabRect(0).size());
    send_mouse(*bar, QEvent::MouseButtonRelease, bar->mapFromGlobal(column->mapToGlobal(below_group)),
               Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  CHECK(column->section_order().mid(0, 3) == (QStringList{channels, layers, history}));
  CHECK(column->section_panel_ids(channels) == (QStringList{channels, paths}));
  CHECK(!column->in_tab_group(layers));
  check_filled("first tab pulled down");

  // set_tab_groups puts the default groups back without a mouse.
  column->set_tab_groups({{layers, channels, paths}});
  QApplication::processEvents();
  QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  CHECK(column->tab_groups() == (QList<QStringList>{{layers, channels, paths}}));
  for (const auto& id : {history, info, palette, color}) {
    CHECK(!column->in_tab_group(id));
    CHECK(column->section_widget(id)->objectName() == id);
  }
  CHECK(splitter->count() == section_count);
  CHECK(window.findChildren<QTabBar*>(QStringLiteral("panelTabGroupTabBar")).size() == 1);
  CHECK(visible_windows() == windows_before);
  check_filled("default groups");
}

// GitHub issue 335: a click on a collapsed panel's title row expands it, a double click
// collapses an expanded one and expands a collapsed one, and a drag from the title row or
// a click on the collapse button toggles nothing extra. Every change goes through the
// collapse button, so the button and the saved layout stay in step.
void ui_panel_title_click_expands_and_double_click_collapses() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  const auto id = QStringLiteral("historyDock");
  auto* label = column->title_label(id);
  auto* toggle = column->collapse_button(id);
  CHECK(label != nullptr && toggle != nullptr);
  if (label == nullptr || toggle == nullptr) {
    return;
  }
  int changes = 0;
  QObject::connect(column, &patchy::ui::PanelColumn::panel_expanded_changed, column,
                   [&](const QString& changed, bool) { changes += changed == id ? 1 : 0; });
  // Presses land on the title text, which passes them up to the row as a real click does.
  const QPoint at(30, label->height() / 2);
  const auto click = [&] {
    send_mouse(*label, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*label, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  // Qt's order for a double click: press, release, double click, release.
  const auto double_click = [&] {
    send_mouse(*label, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*label, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    send_mouse(*label, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*label, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto expect = [&](bool expanded, int expected_changes, const char* context) {
    const bool ok = column->panel_expanded(id) == expanded && toggle->isChecked() == expanded &&
                    changes == expected_changes;
    if (!ok) {
      std::printf("%s: expanded %d, toggle %d, changes %d (expected %d, %d)\n", context,
                  column->panel_expanded(id) ? 1 : 0, toggle->isChecked() ? 1 : 0, changes, expanded ? 1 : 0,
                  expected_changes);
    }
    CHECK(ok);
  };

  // History starts collapsed.
  expect(false, 0, "start");
  click();
  expect(true, 1, "click on collapsed");
  click();
  expect(true, 1, "click on expanded");
  double_click();
  expect(false, 2, "double click on expanded");
  double_click();
  expect(true, 3, "double click on collapsed");
  double_click();
  expect(false, 4, "double click on expanded again");

  // A drag from the title row may move the section but never toggles it.
  send_mouse(*label, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  const QPoint moved = at + QPoint(0, QApplication::startDragDistance() + 2);
  send_mouse(*label, QEvent::MouseMove, moved, Qt::NoButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseButtonRelease, moved, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  expect(false, 4, "drag from collapsed title row");

  // A press released off the row is no click.
  send_mouse(*label, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseButtonRelease, QPoint(at.x(), label->parentWidget()->height() + 1), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  expect(false, 4, "release off the title row");

  // The collapse button keeps its own single toggle per click, double clicks included.
  const auto button_center = toggle->rect().center();
  send_mouse(*toggle, QEvent::MouseButtonPress, button_center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*toggle, QEvent::MouseButtonRelease, button_center, Qt::LeftButton, Qt::NoButton);
  expect(true, 5, "collapse button click");
  send_mouse(*toggle, QEvent::MouseButtonPress, button_center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*toggle, QEvent::MouseButtonRelease, button_center, Qt::LeftButton, Qt::NoButton);
  send_mouse(*toggle, QEvent::MouseButtonDblClick, button_center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*toggle, QEvent::MouseButtonRelease, button_center, Qt::LeftButton, Qt::NoButton);
  expect(true, 7, "collapse button double click");

  // The tab group's title row follows the same rule, as one section.
  auto* layers_label = column->title_label(QStringLiteral("layersDock"));
  CHECK(layers_label != nullptr && column->panel_expanded(QStringLiteral("layersDock")));
  if (layers_label != nullptr) {
    const QPoint layers_at(30, layers_label->height() / 2);
    send_mouse(*layers_label, QEvent::MouseButtonPress, layers_at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*layers_label, QEvent::MouseButtonRelease, layers_at, Qt::LeftButton, Qt::NoButton);
    send_mouse(*layers_label, QEvent::MouseButtonDblClick, layers_at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*layers_label, QEvent::MouseButtonRelease, layers_at, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(!column->panel_expanded(QStringLiteral("channelsDock")));
    send_mouse(*layers_label, QEvent::MouseButtonPress, layers_at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*layers_label, QEvent::MouseButtonRelease, layers_at, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(column->panel_expanded(QStringLiteral("channelsDock")));
  }
  save_widget_artifact("ui_panel_title_click_expands_and_double_click_collapses", *column);
}

// Window > Show Panel Titles (GitHub issue 721). Off, an expanded panel drops its title row:
// a section of its own is the panel alone, a tab group its tab bar over the panel, with the
// front tab's settings gear at the end of the bar. A collapsed section keeps its row, the
// sections keep their heights with no gap, and turning the option back on returns the
// layout as it was. Reset Panels turns the option back on with the rest of the defaults.
void ui_panel_titles_hide_for_expanded_panels() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* action = require_action(window, "windowShowPanelTitlesAction");
  CHECK(column != nullptr && action != nullptr);
  if (column == nullptr || action == nullptr) {
    return;
  }
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  const auto properties = QStringLiteral("propertiesDock");
  const auto history = QStringLiteral("historyDock");
  auto* splitter = column->splitter();
  auto* tab_bar = column->tab_bar(layers);
  QPointer<QToolButton> gear = window.findChild<QToolButton*>(QStringLiteral("layersPanelSettingsButton"));
  auto* layers_title = window.findChild<QWidget*>(QStringLiteral("layersDockTitle"));
  CHECK(tab_bar != nullptr && gear != nullptr && layers_title != nullptr);
  if (tab_bar == nullptr || gear == nullptr || layers_title == nullptr) {
    return;
  }
  CHECK(action->isCheckable() && action->isChecked() && column->titles_visible());
  CHECK(action->text().remove(QLatin1Char('&')) == QStringLiteral("Show Panel Titles"));

  // Properties expanded (a section of its own, no gear), History collapsed.
  patchy::ui::MainWindowTestAccess::show_panel(window, properties);
  column->set_panel_expanded(history, false);
  QApplication::processEvents();
  QApplication::processEvents();
  const auto check_filled = [&](const char* context) {
    QApplication::processEvents();
    QApplication::processEvents();
    int expected_top = 0;
    int last_bottom = -1;
    for (int index = 0; index < splitter->count(); ++index) {
      auto* section = splitter->widget(index);
      if (section->isHidden()) {
        continue;
      }
      if (section->y() != expected_top) {
        std::printf("%s: section %s at y %d, expected %d\n", context, qPrintable(section->objectName()),
                    section->y(), expected_top);
      }
      CHECK(section->y() == expected_top);
      expected_top = section->geometry().bottom() + 1 + splitter->handleWidth();
      last_bottom = section->geometry().bottom();
    }
    CHECK(last_bottom == splitter->height() - 1);
  };
  // The panel under a page's title row: the second item of the page's layout.
  const auto body_of = [&](const QString& id) { return column->panel_page(id)->layout()->itemAt(1)->widget(); };
  check_filled("titles shown");
  for (const auto& id : {layers, properties, history}) {
    CHECK(column->title_row_shown(id));
  }
  CHECK(gear->parentWidget() == layers_title && gear->isVisible());
  const auto sizes_shown = splitter->sizes();
  const auto layers_body_height = body_of(layers)->height();
  const auto title_height = layers_title->height();
  CHECK(title_height > 0);
  const auto history_height = column->section_widget(history)->height();
  // Captures for review: test-artifacts/ui_panel_titles_shown.png and ui_panel_titles_hidden.png.
  save_widget_artifact("ui_panel_titles_shown", *column);

  action->trigger();
  check_filled("titles hidden");
  CHECK(!action->isChecked() && !column->titles_visible());
  // The tab group keeps its tab bar and loses the row under it; the panel takes the room.
  CHECK(!column->title_row_shown(layers) && !layers_title->isVisible());
  CHECK(tab_bar->isVisible());
  CHECK(body_of(layers)->height() == layers_body_height + title_height);
  // A section of its own is its panel alone, from the section's top edge.
  CHECK(!column->title_row_shown(properties));
  CHECK(body_of(properties)->y() == 0);
  CHECK(body_of(properties)->height() == column->section_widget(properties)->height());
  // A collapsed section keeps its row, at the same height.
  CHECK(column->title_row_shown(history));
  CHECK(column->section_widget(history)->height() == history_height);
  // No section changed height.
  if (splitter->sizes() != sizes_shown) {
    std::printf("sizes changed with the titles hidden\n");
  }
  CHECK(splitter->sizes() == sizes_shown);
  // The Layers gear sits at the end of the tab bar's row, and only while Layers is in front.
  auto* section = column->section_widget(layers);
  CHECK(gear != nullptr && gear->isVisible());
  CHECK(gear->parentWidget() != nullptr && gear->parentWidget()->objectName() == QStringLiteral("panelTabGroupCorner"));
  {
    const auto gear_center = gear->mapTo(section, gear->rect().center());
    const QRect bar(tab_bar->mapTo(section, QPoint(0, 0)), tab_bar->size());
    CHECK(gear_center.y() >= bar.top() && gear_center.y() <= bar.bottom());
    CHECK(gear_center.x() > bar.right());
  }
  save_widget_artifact("ui_panel_titles_hidden", *column);

  // Back on, the layout is the one it started from; then off again for the rest.
  action->trigger();
  check_filled("titles shown again");
  CHECK(action->isChecked() && column->titles_visible());
  for (const auto& id : {layers, properties, history}) {
    CHECK(column->title_row_shown(id));
  }
  CHECK(gear->parentWidget() == layers_title && gear->isVisible());
  CHECK(splitter->sizes() == sizes_shown);
  CHECK(body_of(layers)->height() == layers_body_height);
  CHECK(body_of(properties)->y() == title_height);
  action->trigger();
  check_filled("titles hidden again");
  CHECK(!column->title_row_shown(layers) && !column->title_row_shown(properties));
  CHECK(splitter->sizes() == sizes_shown);

  column->bring_to_front(channels);
  QApplication::processEvents();
  CHECK(!column->title_row_shown(channels));
  CHECK(!gear->isVisible());
  column->bring_to_front(layers);
  QApplication::processEvents();
  CHECK(gear->isVisible());

  // Collapsed, the group shows its title row again (the gear back in it); a click on the
  // row expands it and the row goes.
  column->set_panel_expanded(layers, false);
  check_filled("group collapsed with titles hidden");
  CHECK(column->title_row_shown(layers));
  CHECK(gear->parentWidget() == layers_title && gear->isVisible());
  {
    auto* label = column->title_label(layers);
    const QPoint at(30, label->height() / 2);
    send_mouse(*label, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*label, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
  }
  check_filled("group expanded by a click with titles hidden");
  CHECK(column->panel_expanded(layers) && !column->title_row_shown(layers));
  CHECK(gear->parentWidget()->objectName() == QStringLiteral("panelTabGroupCorner"));
  // The same for a section of its own, through its collapse button.
  column->collapse_button(history)->click();
  check_filled("history expanded with titles hidden");
  CHECK(column->panel_expanded(history) && !column->title_row_shown(history));
  column->set_panel_expanded(history, false);
  check_filled("history collapsed with titles hidden");
  CHECK(column->title_row_shown(history));
  CHECK(column->section_widget(history)->height() == history_height);

  // The tab bar's right-click menu still collapses the group and holds the option.
  {
    bool saw_menu = false;
    QTimer::singleShot(0, guarded([&] {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      CHECK(menu != nullptr);
      if (menu == nullptr) {
        return;
      }
      saw_menu = true;
      CHECK(menu->actions().contains(action));
      auto* collapse = menu->findChild<QAction*>(QStringLiteral("panelHeaderCollapseAction"));
      CHECK(collapse != nullptr);
      menu->close();
      if (collapse != nullptr) {
        collapse->trigger();
      }
    }));
    const QPoint position(tab_bar->tabRect(0).center());
    QContextMenuEvent event(QContextMenuEvent::Mouse, position, tab_bar->mapToGlobal(position));
    QApplication::sendEvent(tab_bar, &event);
    QApplication::processEvents();
    CHECK(saw_menu);
    CHECK(!column->panel_expanded(layers));
    column->set_panel_expanded(layers, true);
    check_filled("group expanded again");
  }

  // Reset Panels returns this default with the rest: the option on, the entry checked and
  // every title row back, in the tab groups and on the panels of their own, with no gap.
  CHECK(!action->isChecked() && !column->titles_visible());
  require_action(window, "windowResetPanelsAction")->trigger();
  check_filled("reset panels with titles hidden");
  CHECK(action->isChecked() && column->titles_visible());
  CHECK(gear->parentWidget() == layers_title && gear->isVisible());
  patchy::ui::MainWindowTestAccess::show_panel(window, properties);
  check_filled("properties expanded after the reset");
  for (const auto& id : {layers, QStringLiteral("colorDock"), properties, history, QStringLiteral("infoDock")}) {
    CHECK(column->title_row_shown(id));
  }
  CHECK(body_of(properties)->y() == title_height);
  CHECK(body_of(layers)->y() == title_height);

  // Back on after a layout made while hidden: every row returns with no gap, and no
  // section moves by more than the row it got back (one that sat at its floor grows by it).
  action->trigger();
  column->set_panel_expanded(history, false);
  column->apply_preferred_heights();
  check_filled("first-launch heights with titles hidden");
  CHECK(!column->titles_visible() && !column->title_row_shown(layers));
  const auto sizes_hidden = splitter->sizes();
  action->trigger();
  check_filled("titles shown after a layout made while hidden");
  CHECK(action->isChecked() && column->titles_visible());
  for (const auto& id : {layers, properties, history}) {
    CHECK(column->title_row_shown(id));
  }
  CHECK(gear->parentWidget() == layers_title && gear->isVisible());
  const auto sizes_after = splitter->sizes();
  CHECK(sizes_after.size() == sizes_hidden.size());
  for (int index = 0; index < sizes_after.size() && index < sizes_hidden.size(); ++index) {
    const auto moved = std::abs(sizes_after[index] - sizes_hidden[index]);
    if (moved > title_height) {
      std::printf("section %d went from %d to %d with the titles back\n", index, sizes_hidden[index],
                  sizes_after[index]);
    }
    CHECK(moved <= title_height);
  }
  CHECK(body_of(properties)->y() == title_height);

  // The hidden state in Light: the tab bars and the gears beside them, no row left over.
  action->trigger();
  {
    ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    check_filled("titles hidden in Light");
    CHECK(!column->title_row_shown(layers) && !column->title_row_shown(properties));
    CHECK(column->title_row_shown(history));
    CHECK(gear->isVisible() && gear->parentWidget()->objectName() == QStringLiteral("panelTabGroupCorner"));
    save_widget_artifact("ui_panel_titles_hidden_light", *column);
  }
  QApplication::processEvents();
}

// With the title rows hidden, a panel that has a settings gear keeps it wherever it goes: at
// the end of the tab bar in a group, and in its own title row (which stays) as a section of
// its own. A group that dissolves hands the gear back before its container is deleted.
void ui_panel_titles_hidden_keep_settings_gears() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* action = require_action(window, "windowShowPanelTitlesAction");
  CHECK(column != nullptr && action != nullptr);
  if (column == nullptr || action == nullptr) {
    return;
  }
  const auto layers = QStringLiteral("layersDock");
  const auto channels = QStringLiteral("channelsDock");
  const auto color = QStringLiteral("colorDock");
  const auto palette = QStringLiteral("paletteDock");
  QPointer<QToolButton> layers_gear = window.findChild<QToolButton*>(QStringLiteral("layersPanelSettingsButton"));
  QPointer<QToolButton> color_gear = window.findChild<QToolButton*>(QStringLiteral("colorPanelSettingsButton"));
  CHECK(layers_gear != nullptr && color_gear != nullptr);
  if (layers_gear == nullptr || color_gear == nullptr) {
    return;
  }
  const auto settle = [] {
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
  };
  const auto in_corner = [](const QPointer<QToolButton>& gear) {
    return gear != nullptr && gear->parentWidget() != nullptr &&
           gear->parentWidget()->objectName() == QStringLiteral("panelTabGroupCorner") && gear->isVisible();
  };
  const auto in_title_row = [](const QPointer<QToolButton>& gear, const char* row) {
    return gear != nullptr && gear->parentWidget() != nullptr &&
           gear->parentWidget()->objectName() == QLatin1String(row) && gear->isVisible();
  };
  action->trigger();
  settle();
  CHECK(in_corner(layers_gear));
  CHECK(in_corner(color_gear));
  // Its menu still opens from there.
  CHECK(color_gear->menu() != nullptr && layers_gear->menu() != nullptr);

  // Layers pulled out into a section of its own: its title row stays, with the gear.
  column->separate_panel(layers, 0);
  settle();
  CHECK(!column->in_tab_group(layers));
  CHECK(column->title_row_shown(layers));
  CHECK(in_title_row(layers_gear, "layersDockTitle"));
  // Channels and Paths, left in the group, have no gear and no row.
  CHECK(!column->title_row_shown(channels));
  // Back into the group, in front: the row goes and the gear returns to the tab bar.
  column->merge_panel(layers, channels, 0);
  settle();
  CHECK(column->in_tab_group(layers) && column->panel_in_front(layers));
  CHECK(!column->title_row_shown(layers));
  CHECK(in_corner(layers_gear));

  // Palette leaves the Color group, which dissolves: the gear outlives the group's widgets
  // and Color keeps its row.
  column->separate_panel(palette, column->section_order().size());
  settle();
  CHECK(!column->in_tab_group(color) && !column->in_tab_group(palette));
  CHECK(color_gear != nullptr);
  CHECK(column->title_row_shown(color));
  CHECK(in_title_row(color_gear, "colorDockTitle"));
  // Palette, a section of its own with no gear, has no row while expanded.
  column->set_panel_expanded(palette, true);
  settle();
  CHECK(!column->title_row_shown(palette));
  // A closed front tab hands the corner on: nothing of Layers shows once it is closed.
  column->set_panel_visible(layers, false);
  settle();
  CHECK(layers_gear != nullptr && !layers_gear->isVisible());
  column->set_panel_visible(layers, true);
  settle();
  CHECK(in_corner(layers_gear));

  action->trigger();
  settle();
  CHECK(in_title_row(layers_gear, "layersDockTitle"));
  CHECK(in_title_row(color_gear, "colorDockTitle"));
  CHECK(column->title_row_shown(palette));
}

// Show Panel Titles is saved with the panel layout and read back before the first show,
// whatever the layout version; a record without it shows the titles.
void ui_panel_titles_setting_returns_in_the_next_window() {
  const QStringList keys = {QStringLiteral("window/panelLayoutVersion"), QStringLiteral("window/hiddenPanels"),
                            QStringLiteral("window/collapsedPanels"), QStringLiteral("window/frontPanel"),
                            QStringLiteral("window/panelColumnWidth"), QStringLiteral("window/panelSplitterState"),
                            QStringLiteral("window/panelOrder"), QStringLiteral("window/panelGroups"),
                            QStringLiteral("window/frontPanels"), QStringLiteral("window/showPanelTitles")};
  std::vector<std::unique_ptr<SettingsValueRestorer>> restorers;
  for (const auto& key : keys) {
    restorers.push_back(std::make_unique<SettingsValueRestorer>(key));
  }
  {
    auto settings = patchy::ui::app_settings();
    for (const auto& key : keys) {
      settings.remove(key);
    }
    settings.sync();
  }
  const auto titles_key = QStringLiteral("window/showPanelTitles");
  const auto layers = QStringLiteral("layersDock");
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    CHECK(column->titles_visible());
    require_action(window, "windowShowPanelTitlesAction")->trigger();
    QApplication::processEvents();
    // An offscreen window writes nothing on its own, on the toggle or on close.
    CHECK(!patchy::ui::app_settings().contains(titles_key));
    patchy::ui::MainWindowTestAccess::write_panel_layout(window);
    const auto settings = patchy::ui::app_settings();
    CHECK(settings.contains(titles_key) && !settings.value(titles_key).toBool());
  }
  const auto titles_in_next_window = [&](bool toggle_and_write) {
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    const bool visible = column->titles_visible();
    CHECK(require_action(window, "windowShowPanelTitlesAction")->isChecked() == visible);
    CHECK(column->title_row_shown(layers) == visible);
    if (toggle_and_write) {
      require_action(window, "windowShowPanelTitlesAction")->trigger();
      QApplication::processEvents();
      patchy::ui::MainWindowTestAccess::write_panel_layout(window);
    }
    return visible;
  };
  CHECK(!titles_in_next_window(false));
  {
    // The option is no part of the versioned layout: another version's record keeps it.
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("window/panelLayoutVersion"), 999);
    settings.sync();
  }
  CHECK(!titles_in_next_window(true));
  CHECK(patchy::ui::app_settings().value(titles_key).toBool());
  CHECK(titles_in_next_window(false));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(titles_key);
    settings.sync();
  }
  CHECK(titles_in_next_window(false));
  {
    // A window that starts with the titles hidden: Reset Panels turns them back on, the
    // layout written after it holds the default, and the next window shows the titles.
    auto settings = patchy::ui::app_settings();
    settings.setValue(titles_key, false);
    settings.sync();
  }
  {
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    auto* titles = require_action(window, "windowShowPanelTitlesAction");
    CHECK(!column->titles_visible() && !titles->isChecked() && !column->title_row_shown(layers));
    require_action(window, "windowResetPanelsAction")->trigger();
    QApplication::processEvents();
    CHECK(column->titles_visible() && titles->isChecked() && column->title_row_shown(layers));
    patchy::ui::MainWindowTestAccess::write_panel_layout(window);
    const auto written = patchy::ui::app_settings();
    CHECK(written.contains(titles_key) && written.value(titles_key).toBool());
  }
  CHECK(titles_in_next_window(false));
}

// Right-clicking a panel's title row opens the panel menu (collapse or expand, close, the
// panel toggles, Show Panel Titles and Reset Panels); on the tab group's tab bar the close
// entry closes the whole group.
void ui_panel_header_right_click_opens_panel_menu() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  // Opens the menu on `target`, checks it and triggers the entry named `trigger` (or
  // closes the menu when empty).
  const auto right_click = [&](QWidget* target, const QString& expected_close, const QString& trigger) {
    bool saw_menu = false;
    QTimer::singleShot(0, guarded([&] {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      CHECK(menu != nullptr);
      if (menu == nullptr) {
        return;
      }
      saw_menu = true;
      CHECK(menu->objectName() == QStringLiteral("panelHeaderMenu"));
      auto* close = menu->findChild<QAction*>(QStringLiteral("panelHeaderCloseAction"));
      CHECK(close != nullptr && close->text() == expected_close);
      CHECK(menu->findChild<QAction*>(QStringLiteral("panelHeaderCollapseAction")) != nullptr);
      CHECK(menu->actions().contains(require_action(window, "windowResetPanelsAction")));
      CHECK(menu->actions().contains(require_action(window, "windowShowPanelTitlesAction")));
      CHECK(menu->actions().contains(require_action(window, "windowPanelPaletteAction")));
      QAction* chosen = trigger.isEmpty() ? nullptr : menu->findChild<QAction*>(trigger);
      menu->close();
      if (chosen != nullptr) {
        chosen->trigger();
      }
    }));
    const QPoint position(target->width() / 2, target->height() / 2);
    QContextMenuEvent event(QContextMenuEvent::Mouse, position, target->mapToGlobal(position));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    CHECK(saw_menu);
  };
  for (const char* prefix : {"layers", "channels", "paths", "history", "properties", "info", "palette"}) {
    auto* header = window.findChild<QWidget*>(QLatin1String(prefix) + QStringLiteral("DockTitle"));
    CHECK(header != nullptr);
    if (header == nullptr) {
      continue;
    }
    const auto id = QLatin1String(prefix) + QStringLiteral("Dock");
    patchy::ui::MainWindowTestAccess::show_panel(window, id);
    QApplication::processEvents();
    right_click(header, QStringLiteral("Close Panel"), QString());
  }
  // Close Panel from History's title row closes History only.
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("historyDock"));
  QApplication::processEvents();
  right_click(window.findChild<QWidget*>(QStringLiteral("historyDockTitle")), QStringLiteral("Close Panel"),
              QStringLiteral("panelHeaderCloseAction"));
  CHECK(!column->panel_visible(QStringLiteral("historyDock")));
  CHECK(column->panel_visible(QStringLiteral("propertiesDock")));
  // Collapse from the Properties title row.
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
  QApplication::processEvents();
  right_click(window.findChild<QWidget*>(QStringLiteral("propertiesDockTitle")), QStringLiteral("Close Panel"),
              QStringLiteral("panelHeaderCollapseAction"));
  CHECK(!column->panel_expanded(QStringLiteral("propertiesDock")));
  // The tab bar's menu closes the whole group.
  auto* tab_bar = column->tab_bar(QStringLiteral("layersDock"));
  CHECK(tab_bar != nullptr);
  if (tab_bar != nullptr) {
    right_click(tab_bar, QStringLiteral("Close Tab Group"), QStringLiteral("panelHeaderCloseAction"));
    for (const auto& id : {QStringLiteral("layersDock"), QStringLiteral("channelsDock"), QStringLiteral("pathsDock")}) {
      CHECK(!column->panel_visible(id));
    }
    CHECK(column->section_widget(QStringLiteral("layersDock"))->isHidden());
  }
}

// A right-click on a toolbar lists the panels and toolbars and Reset Panels, as the panel
// header menu does.
void ui_panel_list_opens_on_toolbar_right_click() {
  auto&& [window, canvas] = ShownWindowFixture{};
  {
    std::unique_ptr<QMenu> menu(window.createPopupMenu());
    CHECK(menu != nullptr);
    if (menu == nullptr) {
      return;
    }
    CHECK(menu->objectName() == QStringLiteral("toolbarPanelMenu"));
    for (const char* name : {"windowPanelLayersAction", "windowPanelChannelsAction", "windowPanelPathsAction",
                             "windowPanelHistoryAction", "windowPanelPropertiesAction", "windowPanelInfoAction",
                             "windowPanelColorAction", "windowPanelPaletteAction", "windowShowPanelTitlesAction",
                             "windowResetPanelsAction"}) {
      CHECK(menu->actions().contains(require_action(window, name)));
    }
    for (const char* name : {"toolPalette", "Options"}) {
      CHECK(menu->actions().contains(window.findChild<QToolBar*>(QLatin1String(name))->toggleViewAction()));
    }
  }
  // A right-click on the tool palette opens that menu; the shared entries outlive it.
  auto* toolbar = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  CHECK(toolbar != nullptr);
  if (toolbar == nullptr) {
    return;
  }
  const QPoint position(toolbar->width() / 2, 4);
  QContextMenuEvent event(QContextMenuEvent::Mouse, position, toolbar->mapToGlobal(position));
  QApplication::sendEvent(toolbar, &event);
  QApplication::processEvents();
  auto* open = qobject_cast<QMenu*>(QApplication::activePopupWidget());
  CHECK(open != nullptr && open->objectName() == QStringLiteral("toolbarPanelMenu"));
  if (open != nullptr) {
    CHECK(open->actions().contains(require_action(window, "windowPanelLayersAction")));
    open->close();
    QApplication::processEvents();
  }
  CHECK(require_action(window, "windowPanelLayersAction") != nullptr);
}

// The saved panel layout: closed panels and toolbars, collapsed panels, the tab group's tab order
// and front panel, the section order and heights and a picked column width come back in the next
// window; a version 3 record keeps the default tab order; a record from another layout version is
// ignored. Offscreen windows neither read nor write
// it on their own.
void ui_panel_layout_returns_in_the_next_window() {
  const QStringList keys = {QStringLiteral("window/panelLayoutVersion"), QStringLiteral("window/hiddenPanels"),
                            QStringLiteral("window/collapsedPanels"), QStringLiteral("window/frontPanel"),
                            QStringLiteral("window/panelColumnWidth"), QStringLiteral("window/panelSplitterState"),
                            QStringLiteral("window/panelOrder"), QStringLiteral("window/panelGroups"),
                            QStringLiteral("window/frontPanels"), QStringLiteral("window/showPanelTitles")};
  std::vector<std::unique_ptr<SettingsValueRestorer>> restorers;
  for (const auto& key : keys) {
    restorers.push_back(std::make_unique<SettingsValueRestorer>(key));
  }
  {
    auto settings = patchy::ui::app_settings();
    for (const auto& key : keys) {
      settings.remove(key);
    }
    settings.sync();
  }
  CHECK(!patchy::ui::MainWindowTestAccess::panel_layout_persists());
  const auto color = QStringLiteral("colorDock");
  const auto palette = QStringLiteral("paletteDock");
  const auto layers = QStringLiteral("layersDock");
  const QStringList default_tabs = {layers, QStringLiteral("channelsDock"), QStringLiteral("pathsDock")};
  const QStringList moved_tabs = {QStringLiteral("pathsDock"), layers, QStringLiteral("channelsDock")};
  const auto properties = QStringLiteral("propertiesDock");
  const auto history = QStringLiteral("historyDock");
  bool properties_expanded_before = false;
  int picked_width = 0;
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    properties_expanded_before = column->panel_expanded(properties);
    column->set_panel_expanded(properties, !properties_expanded_before);
    column->set_panel_visible(history, false);
    require_action(window, "windowPanelChannelsAction")->trigger();
    window.findChild<QToolBar*>(QStringLiteral("Options"))->toggleViewAction()->trigger();
    column->move_section(QStringLiteral("infoDock"), 0);
    column->move_tab(QStringLiteral("pathsDock"), 0);
    CHECK(column->section_panel_ids(layers) == moved_tabs);
    column->move_tab(palette, 0);
    column->bring_to_front(palette);
    QApplication::processEvents();
    picked_width = patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window) + 40;
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, picked_width);
    QApplication::processEvents();
    picked_width = patchy::ui::MainWindowTestAccess::right_dock_pinned_width(window);
    CHECK(column->width() == picked_width);
    // Closing an offscreen window writes nothing.
    window.close();
    QApplication::processEvents();
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("window/hiddenPanels")));
    patchy::ui::MainWindowTestAccess::write_panel_layout(window);
    const auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("window/panelLayoutVersion")).toInt() == 6);
    CHECK(settings.value(QStringLiteral("window/panelGroups")).toStringList() ==
          (QStringList{QStringLiteral("paletteDock,colorDock"), moved_tabs.join(QLatin1Char(','))}));
    CHECK(settings.value(QStringLiteral("window/frontPanels")).toStringList() ==
          (QStringList{palette, QStringLiteral("channelsDock")}));
  }
  {
    // Read before the first show, as the constructor does on a desktop.
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    CHECK(!column->panel_visible(history));
    CHECK(column->section_widget(history)->isHidden());
    CHECK(column->panel_visible(QStringLiteral("layersDock")));
    CHECK(window.findChild<QToolBar*>(QStringLiteral("Options"))->isHidden());
    CHECK(!window.findChild<QToolBar*>(QStringLiteral("toolPalette"))->isHidden());
    CHECK(column->panel_expanded(properties) == !properties_expanded_before);
    CHECK(!patchy::ui::MainWindowTestAccess::right_dock_width_follows_content(window));
    CHECK(patchy::ui::MainWindowTestAccess::right_dock_pinned_width(window) == picked_width);
    CHECK(column->width() == picked_width);
    emit window.findChild<QMenu*>(QStringLiteral("windowMenu"))->aboutToShow();
    CHECK(!require_action(window, "windowPanelHistoryAction")->isChecked());
    CHECK(column->panel_in_front(QStringLiteral("channelsDock")));
    CHECK(column->section_order().first() == QStringLiteral("infoDock"));
    CHECK(column->splitter()->widget(0)->objectName() == QStringLiteral("infoDock"));
    CHECK(column->section_panel_ids(layers) == moved_tabs);
    auto* tabs = column->tab_bar(layers);
    auto* stack = column->section_widget(layers)->findChild<QStackedWidget*>();
    CHECK(tabs != nullptr && stack != nullptr);
    if (tabs != nullptr && stack != nullptr) {
      for (int index = 0; index < moved_tabs.size(); ++index) {
        CHECK(stack->widget(index) == column->panel_page(moved_tabs[index]));
        CHECK(tabs->tabText(index) == column->title_label(moved_tabs[index])->text());
      }
      CHECK(stack->currentWidget() == column->panel_page(QStringLiteral("channelsDock")));
    }
    CHECK(column->section_panel_ids(color) == (QStringList{palette, color}));
    CHECK(column->panel_in_front(palette));
    CHECK(column->section_order().value(1) == palette);
  }
  {
    // A version 3 record (from before the tab groups were kept) keeps its choices with the
    // groups and tab order of its time: Layers, Channels and Paths, Color and Palette apart.
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("window/panelLayoutVersion"), 3);
    settings.sync();
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    CHECK(!column->panel_visible(history));
    CHECK(column->section_order().first() == QStringLiteral("infoDock"));
    CHECK(column->section_panel_ids(layers) == default_tabs);
    CHECK(!column->in_tab_group(color));
    CHECK(column->panel_in_front(QStringLiteral("channelsDock")));
  }
  {
    // A record from another layout version is ignored: the defaults stand.
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("window/panelLayoutVersion"), 999);
    settings.sync();
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    CHECK(column->panel_visible(history));
    CHECK(!window.findChild<QToolBar*>(QStringLiteral("Options"))->isHidden());
    CHECK(column->panel_expanded(properties) == properties_expanded_before);
    CHECK(patchy::ui::MainWindowTestAccess::right_dock_width_follows_content(window));
    CHECK(column->section_order().first() == color);
    CHECK(column->section_panel_ids(layers) == default_tabs);
    CHECK(column->section_panel_ids(color) == (QStringList{color, palette}));
    CHECK(column->panel_in_front(color));
  }
}

// Window > Reset Panels returns the first-launch layout: closed panels and toolbars back, the
// first-launch section and tab order, the default collapse states, Layers in front, the content-fit column
// width and the title rows shown (Show Panel Titles back on).
void ui_reset_panels_restores_first_launch_layout() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* tool_palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  CHECK(column != nullptr && tool_palette != nullptr);
  if (column == nullptr || tool_palette == nullptr) {
    return;
  }
  const auto collapse_states = [column] {
    QList<bool> states;
    for (const auto& id : column->panel_ids()) {
      states << column->panel_expanded(id);
    }
    return states;
  };
  const auto defaults = collapse_states();
  column->set_panel_visible(QStringLiteral("paletteDock"), false);
  column->set_panel_visible(QStringLiteral("pathsDock"), false);
  require_action(window, "windowPanelChannelsAction")->trigger();
  column->set_panel_expanded(QStringLiteral("historyDock"), !column->panel_expanded(QStringLiteral("historyDock")));
  tool_palette->toggleViewAction()->trigger();
  column->move_section(QStringLiteral("propertiesDock"), 0);
  column->move_section(QStringLiteral("layersDock"), 5);
  column->move_tab(QStringLiteral("layersDock"), 3);
  CHECK(column->section_panel_ids(QStringLiteral("layersDock")) ==
        (QStringList{QStringLiteral("channelsDock"), QStringLiteral("pathsDock"), QStringLiteral("layersDock")}));
  column->merge_panel(QStringLiteral("colorDock"), QStringLiteral("infoDock"));
  column->separate_panel(QStringLiteral("pathsDock"), 0);
  patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(
      window, patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window) + 60);
  QApplication::processEvents();
  CHECK(!column->panel_visible(QStringLiteral("paletteDock")));
  CHECK(tool_palette->isHidden());
  CHECK(!patchy::ui::MainWindowTestAccess::right_dock_width_follows_content(window));
  auto* show_titles = require_action(window, "windowShowPanelTitlesAction");
  show_titles->trigger();
  QApplication::processEvents();
  CHECK(!show_titles->isChecked() && !column->titles_visible());

  require_action(window, "windowResetPanelsAction")->trigger();
  QApplication::processEvents();
  QApplication::processEvents();
  for (const auto& id : column->panel_ids()) {
    // Every panel reopens but Assets and Glyphs, which a first launch leaves closed.
    CHECK(column->panel_visible(id) == (id != QStringLiteral("assetsDock") && id != QStringLiteral("glyphsDock")));
  }
  // Show Panel Titles is back on, and every section shows its title row: the front tab of
  // each group and each panel of its own.
  CHECK(show_titles->isChecked() && column->titles_visible());
  for (const auto& id : {QStringLiteral("colorDock"), QStringLiteral("layersDock"), QStringLiteral("propertiesDock"),
                         QStringLiteral("infoDock"), QStringLiteral("historyDock")}) {
    CHECK(column->title_row_shown(id));
  }
  CHECK(column->panel_in_front(QStringLiteral("layersDock")));
  CHECK(collapse_states() == defaults);
  const QStringList tab_order = {QStringLiteral("layersDock"), QStringLiteral("channelsDock"),
                                 QStringLiteral("pathsDock")};
  CHECK(column->section_panel_ids(QStringLiteral("layersDock")) == tab_order);
  CHECK(column->tab_groups() ==
        (QList<QStringList>{{QStringLiteral("colorDock"), QStringLiteral("paletteDock")}, tab_order}));
  CHECK(column->panel_in_front(QStringLiteral("colorDock")));
  if (auto* tabs = column->tab_bar(QStringLiteral("layersDock")); tabs != nullptr) {
    auto* stack = column->section_widget(QStringLiteral("layersDock"))->findChild<QStackedWidget*>();
    for (int index = 0; index < tab_order.size(); ++index) {
      CHECK(tabs->tabText(index) == column->title_label(tab_order[index])->text());
      CHECK(stack != nullptr && stack->widget(index) == column->panel_page(tab_order[index]));
    }
    CHECK(tabs->currentIndex() == 0);
  }
  CHECK(column->section_order().first() == QStringLiteral("colorDock"));
  // Top to bottom in the first-launch order: the Color and Palette group, the Layers group,
  // then Properties, Info and History, and the Assets and Glyphs panels, closed again.
  auto* splitter = column->splitter();
  const QStringList order = {QStringLiteral("panelTabGroup"), QStringLiteral("panelTabGroup"),
                             QStringLiteral("propertiesDock"), QStringLiteral("infoDock"),
                             QStringLiteral("historyDock"),    QStringLiteral("assetsDock"),
                             QStringLiteral("glyphsDock")};
  CHECK(splitter->count() == order.size());
  for (int index = 0; index < splitter->count(); ++index) {
    CHECK(splitter->widget(index)->objectName() == order.value(index));
    CHECK(splitter->widget(index)->isVisible() == (index < 5));
  }
  CHECK(!tool_palette->isHidden());
  CHECK(window.toolBarArea(tool_palette) == Qt::LeftToolBarArea);
  CHECK(patchy::ui::MainWindowTestAccess::right_dock_width_follows_content(window));
  CHECK(patchy::ui::MainWindowTestAccess::right_dock_pinned_width(window) ==
        patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window));
  CHECK(column->width() == patchy::ui::MainWindowTestAccess::right_dock_pinned_width(window));
  emit window.findChild<QMenu*>(QStringLiteral("windowMenu"))->aboutToShow();
  CHECK(require_action(window, "windowPanelPaletteAction")->isChecked());
}

// Reset Panels used to re-add every dock, and the column's minimum briefly asked for more
// height than the window had: the window grew past the bottom of the screen. It keeps its
// size and place, on a short screen too.
// Screen modes (GitHub issue 212): F cycles Standard, Full Screen with Menus and Full
// Screen; the window goes full screen in both, the canvas-only mode hides the menu bar,
// toolbars, panel column, document tabs and status bar (rulers stay as they were), and
// Standard brings back exactly what was shown before, a toolbar the user had hidden
// staying hidden. F is a plain key, so a focused text field keeps it.
void ui_screen_modes_cycle_hide_chrome_and_restore_standard() {
  using patchy::ui::MainWindow;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* cycle = require_action(window, "viewScreenModeCycleAction");
  auto* standard = require_action(window, "viewScreenModeStandardAction");
  auto* with_menus = require_action(window, "viewScreenModeFullWithMenusAction");
  auto* full = require_action(window, "viewScreenModeFullAction");
  auto* rulers = require_action(window, "viewToggleRulersAction");
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* tool_palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  CHECK(cycle != nullptr && standard != nullptr && with_menus != nullptr && full != nullptr && rulers != nullptr &&
        column != nullptr && tabs != nullptr && tool_palette != nullptr && options_bar != nullptr);
  if (cycle == nullptr || standard == nullptr || with_menus == nullptr || full == nullptr || rulers == nullptr ||
      column == nullptr || tabs == nullptr || tool_palette == nullptr || options_bar == nullptr) {
    return;
  }
  CHECK(cycle->shortcut() == QKeySequence(Qt::Key_F));
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard && standard->isChecked());
  if (!rulers->isChecked()) {
    rulers->trigger();
  }
  // The user's own layout: the Options bar hidden from the Window menu.
  options_bar->hide();
  QApplication::processEvents();
  const auto before_geometry = window.geometry();
  const auto column_width = column->width();
  const bool cycle_carried_before = window.actions().contains(cycle);
  const auto hint = [&window]() { return window.findChild<QWidget*>(QStringLiteral("screenModeHint")); };

  // A focused text field keeps the F it types.
  auto* zoom_edit = window.statusBar()->findChild<QLineEdit*>(QStringLiteral("statusZoomEdit"));
  CHECK(zoom_edit != nullptr);
  if (zoom_edit != nullptr) {
    zoom_edit->setFocus();
    QApplication::processEvents();
    QTest::keyClick(zoom_edit, Qt::Key_F);
    QApplication::processEvents();
    CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
  }

  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_F);
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus);
  CHECK(with_menus->isChecked() && !standard->isChecked());
  CHECK(window.isFullScreen());
  CHECK(window.menuBar()->isVisible() && tool_palette->isVisible() && options_bar->isHidden());
  CHECK(column->isVisible() && tabs->tabBar()->isVisible() && window.statusBar()->isVisible());
  CHECK(hint() != nullptr && hint()->isVisible());
  CHECK(hint() != nullptr && hint()->accessibleName() == QStringLiteral("Press Esc to exit full screen"));
  save_widget_artifact("issue_212_full_screen_with_menus", window);

  // F again with the canvas focused: the canvas alone, rulers kept.
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_F);
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreen && full->isChecked());
  CHECK(window.isFullScreen());
  CHECK(window.menuBar()->isHidden() && tool_palette->isHidden() && options_bar->isHidden());
  CHECK(column->isHidden() && tabs->tabBar()->isHidden() && window.statusBar()->isHidden());
  CHECK(rulers->isChecked() && canvas->rulers_visible());
  CHECK(hint() != nullptr && hint()->isVisible());
  CHECK(hint() != nullptr && hint()->accessibleName() == QStringLiteral("Press F or Esc to exit full screen"));
  // The window carries the hidden bars' commands, so their shortcuts still match.
  CHECK(window.actions().contains(cycle));
  save_widget_artifact("issue_212_full_screen", window);
  // A document opened meanwhile keeps the tabs hidden.
  patchy::ui::MainWindowTestAccess::create_default_document(window);
  QApplication::processEvents();
  CHECK(tabs->tabBar()->isHidden());

  // F from the canvas-only view, with the menu bar hidden: back to Standard.
  canvas = require_canvas(window);
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_F);
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard && standard->isChecked());
  CHECK(!window.isFullScreen());
  CHECK(window.geometry() == before_geometry);
  CHECK(window.menuBar()->isVisible() && tool_palette->isVisible() && options_bar->isHidden());
  CHECK(column->isVisible() && tabs->tabBar()->isVisible() && window.statusBar()->isVisible());
  CHECK(column->width() == column_width);
  CHECK(hint() == nullptr || hint()->isHidden());
  CHECK(window.actions().contains(cycle) == cycle_carried_before);
  options_bar->show();
  QApplication::processEvents();
}

// A maximized window leaves either full-screen mode maximized again (GitHub issue 491):
// the F cycle, Escape from Full Screen with Menus, and on a real Windows window also
// after an OS maximize (a native zoom, as a snap or Win+Up makes).
void ui_screen_modes_return_to_maximized() {
  using patchy::ui::MainWindow;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* with_menus = require_action(window, "viewScreenModeFullWithMenusAction");
  CHECK(with_menus != nullptr);
  if (with_menus == nullptr) {
    return;
  }
  window.showMaximized();
  CHECK(process_events_until([&window] { return window.isMaximized(); }));
  process_events_for(100);
  const auto maximized_geometry = window.geometry();
  const auto back_to_maximized = [&](const char* how) {
    const bool back = process_events_until([&] {
      return window.screen_mode() == MainWindow::ScreenMode::Standard && !window.isFullScreen() &&
             window.isMaximized() && window.geometry() == maximized_geometry;
    });
    if (!back) {
      patchy::test::report_failure(
          QStringLiteral("%1: maximized %2, full screen %3, geometry %4,%5 %6x%7, expected %8,%9 %10x%11")
              .arg(QString::fromLatin1(how))
              .arg(window.isMaximized())
              .arg(window.isFullScreen())
              .arg(window.geometry().x())
              .arg(window.geometry().y())
              .arg(window.geometry().width())
              .arg(window.geometry().height())
              .arg(maximized_geometry.x())
              .arg(maximized_geometry.y())
              .arg(maximized_geometry.width())
              .arg(maximized_geometry.height())
              .toStdString());
    }
  };

  // F through both full-screen modes and back.
  for (int press = 0; press < 3; ++press) {
    canvas = require_canvas(window);
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_F);
    process_events_for(50);
    if (press < 2) {
      CHECK(window.isFullScreen());
    }
  }
  back_to_maximized("F cycle");

  // Escape out of Full Screen with Menus.
  with_menus->trigger();
  process_events_for(50);
  CHECK(window.isFullScreen());
  canvas = require_canvas(window);
  canvas->setFocus();
  send_key(*canvas, Qt::Key_Escape);
  back_to_maximized("Escape");

#ifdef Q_OS_WIN
  if (QGuiApplication::platformName() == QStringLiteral("windows")) {
    // An OS maximize (a native zoom, whose normal placement is the restored size): restore,
    // give the window its own normal bounds, then let Windows zoom it.
    patchy::ui::MainWindowTestAccess::restore_window_from_maximize(window);
    CHECK(process_events_until([&window] { return !window.isMaximized(); }));
    const QRect normal(maximized_geometry.topLeft() + QPoint(60, 50), QSize(940, 720));
    window.setGeometry(normal);
    process_events_for(100);
    SendMessageW(reinterpret_cast<HWND>(window.winId()), WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    CHECK(process_events_until([&window] { return window.isMaximized(); }));
    process_events_for(100);
    CHECK(window.geometry() == maximized_geometry);
    for (int press = 0; press < 3; ++press) {
      canvas = require_canvas(window);
      canvas->setFocus();
      QTest::keyClick(canvas, Qt::Key_F);
      process_events_for(50);
    }
    back_to_maximized("F cycle after an OS maximize");
    // Restoring afterwards still returns to the normal bounds.
    patchy::ui::MainWindowTestAccess::restore_window_from_maximize(window);
    CHECK(process_events_until([&window] { return !window.isMaximized(); }));
    CHECK(window.geometry().size() == normal.size());

    // The maximize control's maximize, back from full screen, then a Windows restore (as a
    // title-bar double-click or Win+Down makes) or the maximize control's restore.
    for (const bool windows_restore : {true, false}) {
      window.showMaximized();
      CHECK(process_events_until([&window] { return window.isMaximized(); }));
      process_events_for(100);
      // Twice before the control's restore: the second trip starts from a returned window.
      for (int trip = 0; trip < (windows_restore ? 1 : 2); ++trip) {
        for (int press = 0; press < 3; ++press) {
          canvas = require_canvas(window);
          canvas->setFocus();
          QTest::keyClick(canvas, Qt::Key_F);
          process_events_for(50);
        }
        back_to_maximized("F cycle after the maximize control");
      }
      if (windows_restore) {
        SendMessageW(reinterpret_cast<HWND>(window.winId()), WM_SYSCOMMAND, SC_RESTORE, 0);
      } else {
        patchy::ui::MainWindowTestAccess::restore_window_from_maximize(window);
      }
      CHECK(process_events_until([&window] { return !window.isMaximized(); }));
      process_events_for(100);
      if (window.geometry().size() != normal.size()) {
        patchy::test::report_failure(QStringLiteral("%1 restore: %2x%3, expected %4x%5")
                                         .arg(windows_restore ? QStringLiteral("Windows") : QStringLiteral("Control"))
                                         .arg(window.geometry().width())
                                         .arg(window.geometry().height())
                                         .arg(normal.width())
                                         .arg(normal.height())
                                         .toStdString());
      }
    }
  }
#endif
}

// The route of the GitHub issue 491 follow-up (KDE Plasma): a maximized window, the tool
// palette's screen mode button into Full Screen with Menus, Escape back, twice; it comes back
// maximized. On Linux the window keeps its maximized state under full screen, so a Wayland
// compositor is asked only to enter and leave full screen (KWin ignores a maximize that
// arrives while the window is still full screen). A window that was not maximized comes
// back at its own size.
void ui_screen_modes_palette_button_and_escape_return_to_maximized() {
  using patchy::ui::MainWindow;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* button = window.findChild<QToolButton*>(QStringLiteral("screenModeButton"));
  CHECK(button != nullptr);
  if (button == nullptr) {
    return;
  }
  const auto round_trip = [&](const char* how, bool maximized, const QRect& expected) {
    QTest::mouseClick(button, Qt::LeftButton);
    process_events_for(50);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus);
    CHECK(window.isFullScreen());
#ifdef Q_OS_LINUX
    CHECK(window.windowState().testFlag(Qt::WindowMaximized) == maximized);
#endif
    canvas = require_canvas(window);
    canvas->setFocus();
    send_key(*canvas, Qt::Key_Escape);
    const bool back = process_events_until([&] {
      return window.screen_mode() == MainWindow::ScreenMode::Standard && !window.isFullScreen() &&
             window.isMaximized() == maximized && window.geometry() == expected;
    });
    if (!back) {
      patchy::test::report_failure(
          QStringLiteral("%1: maximized %2, full screen %3, geometry %4,%5 %6x%7, expected %8,%9 %10x%11")
              .arg(QString::fromLatin1(how))
              .arg(window.isMaximized())
              .arg(window.isFullScreen())
              .arg(window.geometry().x())
              .arg(window.geometry().y())
              .arg(window.geometry().width())
              .arg(window.geometry().height())
              .arg(expected.x())
              .arg(expected.y())
              .arg(expected.width())
              .arg(expected.height())
              .toStdString());
    }
  };

  window.showMaximized();
  CHECK(process_events_until([&window] { return window.isMaximized(); }));
  process_events_for(100);
  const auto maximized_geometry = window.geometry();
  round_trip("first trip", true, maximized_geometry);
  round_trip("second trip", true, maximized_geometry);

  window.showNormal();
  CHECK(process_events_until([&window] { return !window.isMaximized(); }));
  // Smaller than the screen, which the fixture's own size may already fill (offscreen).
  window.resize(maximized_geometry.size() - QSize(120, 90));
  process_events_for(100);
  const auto normal_geometry = window.geometry();
  CHECK(normal_geometry != maximized_geometry);
  round_trip("from a normal window", false, normal_geometry);
}

// In Full Screen with Menus the menu bar is still the custom title bar (Windows and Linux):
// a double-click on its blank part returns to Standard, where it would maximize or
// restore (GitHub issue 212 follow-up). A click or a drag there does nothing, and a
// double-click on a menu title keeps opening that menu without leaving full screen.
void ui_screen_modes_title_bar_double_click_returns_to_standard() {
  using patchy::ui::MainWindow;
  if (!MainWindow::use_custom_window_chrome()) {
    patchy::test::skip("native window frame owns the title bar on this platform");
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  static_cast<void>(canvas);
  auto* with_menus = require_action(window, "viewScreenModeFullWithMenusAction");
  auto* bar = window.menuBar();
  auto* controls = window.findChild<QWidget*>(QStringLiteral("windowChromeControls"));
  CHECK(with_menus != nullptr && bar != nullptr && controls != nullptr && !bar->actions().isEmpty());
  if (with_menus == nullptr || bar == nullptr || controls == nullptr || bar->actions().isEmpty()) {
    return;
  }
  const auto before_geometry = window.geometry();
  const bool before_maximized = window.isMaximized();
  with_menus->trigger();
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus && window.isFullScreen());
  const auto full_geometry = window.geometry();

  // A blank spot of the bar: not a menu title, not the window controls.
  QPoint blank(-1, bar->height() / 2);
  // Not the overflow button either, which a window too narrow for every title shows
  // just left of the controls.
  const auto* overflow = bar->findChild<QWidget*>(QStringLiteral("qt_menubar_ext_button"));
  for (int x = controls->x() - 1; x >= 0; --x) {
    if (bar->actionAt(QPoint(x, blank.y())) == nullptr &&
        (overflow == nullptr || !overflow->isVisible() || !overflow->geometry().contains(QPoint(x, blank.y())))) {
      blank.setX(x);
      break;
    }
  }
  CHECK(blank.x() >= 0);
  CHECK(patchy::ui::MainWindowTestAccess::title_bar_drag_area_contains(window, blank));
  const auto double_click = [&](QPoint point) {
    send_mouse(*bar, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*bar, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
    send_mouse(*bar, QEvent::MouseButtonDblClick, point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*bar, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto close_popups = [] {
    for (int pass = 0; pass < 4 && QApplication::activePopupWidget() != nullptr; ++pass) {
      QApplication::activePopupWidget()->close();
      QApplication::processEvents();
    }
  };

  // A click and a drag on the blank part change nothing.
  send_mouse(*bar, QEvent::MouseButtonPress, blank, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*bar, QEvent::MouseButtonRelease, blank, Qt::LeftButton, Qt::NoButton);
  const QPoint dragged = blank + QPoint(-QApplication::startDragDistance() * 4, 30);
  send_mouse(*bar, QEvent::MouseButtonPress, blank, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*bar, QEvent::MouseMove, dragged, Qt::NoButton, Qt::LeftButton);
  send_mouse(*bar, QEvent::MouseButtonRelease, dragged, Qt::LeftButton, Qt::NoButton);
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus && window.isFullScreen());
  CHECK(window.geometry() == full_geometry);

  // A double-click on a menu title is the menu's, not the title bar's.
  double_click(bar->actionGeometry(bar->actions().constFirst()).center());
  close_popups();
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus && window.isFullScreen());

  // On the blank part it returns to Standard with the window as it was.
  double_click(blank);
  process_events_for(50);
  close_popups();
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
  CHECK(!window.isFullScreen());
  CHECK(window.isMaximized() == before_maximized);
  CHECK(window.geometry() == before_geometry);
}

// The ways back without menus (GitHub issue 212): Escape leaves either full-screen mode
// once nothing on the canvas uses it (a Free Transform keeps its Escape first), and the
// canvas right-click menu offers Exit Full Screen, on the document and the pasteboard.
void ui_screen_modes_escape_and_context_menu_return_to_standard() {
  using patchy::ui::MainWindow;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* full = require_action(window, "viewScreenModeFullAction");
  auto* with_menus = require_action(window, "viewScreenModeFullWithMenusAction");
  CHECK(full != nullptr && with_menus != nullptr);
  if (full == nullptr || with_menus == nullptr) {
    return;
  }
  for (auto* mode : {full, with_menus}) {
    mode->trigger();
    process_events_for(50);
    CHECK(window.screen_mode() != MainWindow::ScreenMode::Standard);
    canvas->setFocus();
    send_key(*canvas, Qt::Key_Escape);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
    CHECK(!window.isFullScreen());
  }

  // A transform in progress takes the first Escape.
  canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(90, 80)),
       canvas->widget_position_for_document_point(QPoint(150, 125)));
  canvas->set_primary_color(QColor(40, 130, 230));
  require_action(window, "layerFillForegroundAction")->trigger();
  require_action(window, "editDeselectAction")->trigger();
  full->trigger();
  process_events_for(50);
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  canvas->setFocus();
  send_key(*canvas, Qt::Key_Escape);
  CHECK(!canvas->free_transform_active());
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreen);
  send_key(*canvas, Qt::Key_Escape);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);

  // The Brush's right-click opens its settings panel, with the canvas menu's commands below.
  const auto right_click = [&](QPoint point) {
    send_mouse(*canvas, QEvent::MouseButtonPress, point, Qt::RightButton, Qt::RightButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, point, Qt::RightButton, Qt::NoButton);
    QApplication::processEvents();
    return canvas->brush_panel();
  };
  const auto exit_entry = [](const patchy::ui::CanvasBrushPanel* panel) -> QAction* {
    if (panel == nullptr) {
      return nullptr;
    }
    for (auto* action : panel->commands()) {
      if (action->objectName() == QStringLiteral("canvasExitFullScreenAction")) {
        return action;
      }
    }
    return nullptr;
  };
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_zoom_centered(0.25);
  QApplication::processEvents();
  // Standard offers no Exit Full Screen.
  CHECK(exit_entry(right_click(canvas->widget_position_for_document_point(QPoint(-300, -300)))) == nullptr);
  CHECK(canvas->close_brush_panel());
  full->trigger();
  process_events_for(50);
  canvas->set_zoom_centered(0.25);
  QApplication::processEvents();
  CHECK(exit_entry(right_click(canvas->widget_position_for_document_point(QPoint(-300, -300)))) != nullptr);
  CHECK(canvas->close_brush_panel());
  auto* panel = right_click(canvas->widget_position_for_document_point(QPoint(200, 200)));
  auto* exit_action = exit_entry(panel);
  CHECK(exit_action != nullptr && exit_action->text() == QStringLiteral("Exit Full Screen"));
  if (exit_action != nullptr) {
    // Escape closes the panel first and leaves full screen with the next press.
    canvas->setFocus();
    send_key(*canvas, Qt::Key_Escape);
    CHECK(canvas->brush_panel() == nullptr);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreen);
    panel = right_click(canvas->widget_position_for_document_point(QPoint(200, 200)));
    CHECK(panel != nullptr && panel->command_row(exit_action) != nullptr);
    if (panel != nullptr && panel->command_row(exit_action) != nullptr) {
      auto* row = panel->command_row(exit_action);
      send_mouse(*row, QEvent::MouseButtonPress, row->rect().center(), Qt::LeftButton, Qt::LeftButton);
      send_mouse(*row, QEvent::MouseButtonRelease, row->rect().center(), Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
    }
    CHECK(canvas->brush_panel() == nullptr);
  }
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
  CHECK(!window.isFullScreen());
}

// The tool palette's screen mode button (GitHub issue 212 follow-up): one row under Quick
// Mask, 22 px at Normal. A click cycles like F, its icon and tooltip follow the mode, and a
// right-click opens the View > Screen Mode actions beside it with the current mode checked.
void ui_screen_mode_button_cycles_and_lists_modes() {
  using patchy::ui::MainWindow;
  SettingsValueRestorer restore_icon_size(QStringLiteral("preferences/toolbarIconSize"));
  patchy::ui::set_stored_toolbar_icon_size(patchy::ui::ToolbarIconSize::Normal);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  auto* footer = window.findChild<patchy::ui::ToolPaletteFooter*>(QStringLiteral("toolPaletteFooter"));
  auto* button = window.findChild<QToolButton*>(QStringLiteral("screenModeButton"));
  auto* standard = require_action(window, "viewScreenModeStandardAction");
  auto* with_menus = require_action(window, "viewScreenModeFullWithMenusAction");
  auto* full = require_action(window, "viewScreenModeFullAction");
  auto* cycle = require_action(window, "viewScreenModeCycleAction");
  CHECK(palette != nullptr && footer != nullptr && button != nullptr);
  if (palette == nullptr || footer == nullptr || button == nullptr || standard == nullptr || with_menus == nullptr ||
      full == nullptr || cycle == nullptr) {
    return;
  }
  // One 22 px row under Quick Mask, inside the footer, centered like Quick Mask.
  auto* quick_mask = footer->quick_mask_button();
  CHECK(footer->screen_mode_button() == button);
  CHECK(footer->height() == patchy::ui::ToolPaletteFooter::kHeight);
  CHECK(patchy::ui::ToolPaletteFooter::kScreenModeRowHeight == 22);
  CHECK(footer->rect().adjusted(0, 0, -1, 0).contains(button->geometry()));
  CHECK(quick_mask != nullptr && button->geometry().top() >= quick_mask->geometry().bottom());
  CHECK(quick_mask != nullptr && button->geometry().center().x() == quick_mask->geometry().center().x());
  CHECK(button->height() <= patchy::ui::ToolPaletteFooter::kScreenModeRowHeight);
  CHECK(button->property("toolFlyout").toBool());
  CHECK(button->popupMode() == QToolButton::DelayedPopup);

  // The three mode icons differ, and the button shows the current one.
  QList<QImage> icons;
  for (auto* action : {standard, with_menus, full}) {
    icons << action->icon().pixmap(64, 64).toImage();
  }
  CHECK(icons[0] != icons[1] && icons[1] != icons[2] && icons[0] != icons[2]);
  {
    QImage sheet(3 * 72 + 8, 80, QImage::Format_ARGB32);
    sheet.fill(patchy::ui::theme().tool_palette_bg);
    QPainter painter(&sheet);
    for (int index = 0; index < icons.size(); ++index) {
      painter.drawImage(QPoint(8 + index * 72, 8), icons[index]);
    }
    painter.end();
    save_image_artifact("issue_212_screen_mode_icons", sheet);
  }
  const auto shows = [&button](QAction* action) {
    return button->icon().pixmap(17, 17).toImage() == action->icon().pixmap(17, 17).toImage();
  };
  CHECK(shows(standard));
  CHECK(button->toolTip().contains(QStringLiteral("Screen Mode: Standard (F)")));
  save_image_artifact("issue_212_palette_footer_normal",
                      palette->grab(QRect(0, footer->geometry().top(), palette->width(), footer->height())).toImage());

  // A click cycles, like F.
  QTest::mouseClick(button, Qt::LeftButton);
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreenWithMenus);
  CHECK(shows(with_menus));
  CHECK(button->toolTip().contains(QStringLiteral("Screen Mode: Full Screen with Menus (F)")));

  // A right-click opens the mode list beside the button, the current mode checked
  // (showMenu runs the menu's own loop, so the checks run inside it). Like a tool flyout
  // it shows each mode's own icon at the palette's icon size with the same menu sheet;
  // Cycle stays text only, and the View menu keeps its entries icon-free once it closes.
  auto* menu = button->menu();
  CHECK(menu != nullptr && menu->objectName() == QStringLiteral("screenModeFlyoutMenu"));
  auto* marquee = window.findChild<QToolButton*>(QStringLiteral("marqueeToolButton"));
  CHECK(marquee != nullptr && marquee->menu() != nullptr && menu != nullptr &&
        menu->styleSheet() == marquee->menu()->styleSheet());
  const std::pair<QAction*, const char*> mode_icons[] = {{standard, "screen-mode-standard"},
                                                         {with_menus, "screen-mode-full-with-menus"},
                                                         {full, "screen-mode-full"}};
  if (menu != nullptr) {
    bool shown = false;
    QTimer::singleShot(0, guarded([&] {
      shown = menu->isVisible();
      CHECK(menu->actions().contains(standard) && menu->actions().contains(with_menus) &&
            menu->actions().contains(full) && menu->actions().contains(cycle));
      CHECK(with_menus->isChecked() && !standard->isChecked() && !full->isChecked());
      const int extent = palette->iconSize().width();
      CHECK(menu->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, menu) == extent);
      for (const auto& [action, icon_name] : mode_icons) {
        CHECK(!action->icon().isNull() && action->isIconVisibleInMenu());
        const auto expected = patchy::ui::themed_svg_icon(QString::fromLatin1(icon_name));
        CHECK(action->icon().pixmap(extent, extent).toImage() == expected.pixmap(extent, extent).toImage());
      }
      CHECK(cycle->icon().isNull());
      CHECK(menu->geometry().left() >= button->mapToGlobal(QPoint(button->width(), 0)).x());
      save_widget_artifact("issue_212_screen_mode_menu", *menu);
      menu->close();
    }));
    send_mouse(*button, QEvent::MouseButtonPress, button->rect().center(), Qt::RightButton, Qt::RightButton);
    QApplication::processEvents();
    CHECK(shown);
    CHECK(!menu->isVisible());
    for (const auto& [action, icon_name] : mode_icons) {
      static_cast<void>(icon_name);
      CHECK(!action->isIconVisibleInMenu());
    }
  }
  standard->trigger();
  process_events_for(50);
  CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
  CHECK(shows(standard));
  CHECK(!window.isFullScreen());

  // Biggest: the button scales with the footer and stays inside it.
  patchy::ui::set_stored_toolbar_icon_size(patchy::ui::ToolbarIconSize::Biggest);
  {
    MainWindow big;
    big.resize(1100, 900);
    show_window(big);
    QApplication::processEvents();
    auto* big_palette = big.findChild<QToolBar*>(QStringLiteral("toolPalette"));
    auto* big_footer = big.findChild<patchy::ui::ToolPaletteFooter*>(QStringLiteral("toolPaletteFooter"));
    auto* big_button = big.findChild<QToolButton*>(QStringLiteral("screenModeButton"));
    CHECK(big_palette != nullptr && big_footer != nullptr && big_button != nullptr);
    if (big_palette != nullptr && big_footer != nullptr && big_button != nullptr) {
      CHECK(big_footer->rect().adjusted(0, 0, -1, 0).contains(big_button->geometry()));
      CHECK(big_button->iconSize().width() > button->iconSize().width());
      save_image_artifact("issue_212_palette_footer_biggest",
                          big_palette->grab(QRect(0, big_footer->geometry().top(), big_palette->width(),
                                                  big_footer->height()))
                              .toImage());
    }
  }
}

void ui_reset_panels_keeps_the_window_geometry() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  const int short_screen = 720;
  patchy::ui::MainWindowTestAccess::set_available_window_height(window, short_screen);
  patchy::ui::MainWindowTestAccess::fit_right_dock_floors_to_screen(window);
  window.resize(1100, short_screen);
  QApplication::processEvents();
  // Expanded panels ask for the most height.
  for (const auto& id : column->panel_ids()) {
    column->set_panel_expanded(id, true);
  }
  QApplication::processEvents();
  QApplication::processEvents();
  window.resize(1100, short_screen);
  QApplication::processEvents();
  const auto before = window.geometry();
  column->set_panel_visible(QStringLiteral("historyDock"), false);
  QApplication::processEvents();
  require_action(window, "windowResetPanelsAction")->trigger();
  for (int pass = 0; pass < 4; ++pass) {
    QApplication::processEvents();
  }
  CHECK(window.geometry() == before);
  // The column still fits that screen once the layout settles.
  CHECK(window.minimumSizeHint().height() <= before.height());
  patchy::ui::MainWindowTestAccess::set_available_window_height(window, 0);
}

// The Layers panel's new fill or adjustment layer button (GitHub issue 252) lists the fill
// layers, a separator, then the adjustments, exactly as Layer > New Fill Layer and Layer >
// New Adjustment Layer do, so a new kind lands in both.
void ui_layer_panel_new_layer_menu_lists_fills_and_adjustments() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* button = window.findChild<QToolButton*>(QStringLiteral("layerNewAdjustmentButton"));
  auto* fill_menu = window.findChild<QMenu*>(QStringLiteral("layerNewFillMenu"));
  auto* adjustment_menu = window.findChild<QMenu*>(QStringLiteral("layerNewAdjustmentMenu"));
  CHECK(button != nullptr && fill_menu != nullptr && adjustment_menu != nullptr);
  if (button == nullptr || fill_menu == nullptr || adjustment_menu == nullptr || button->menu() == nullptr) {
    CHECK(false);
    return;
  }
  auto* panel_menu = button->menu();
  CHECK(panel_menu->objectName() == QStringLiteral("layerNewAdjustmentButtonMenu"));

  // Review capture: the panel menu as it opens.
  panel_menu->popup(button->mapToGlobal(QPoint(0, button->height())));
  QApplication::processEvents();
  save_widget_artifact("issue_252_panel_menu", *panel_menu);
  panel_menu->hide();
  QApplication::processEvents();

  const auto texts = [](const QMenu& menu) {
    QStringList out;
    for (const auto* action : menu.actions()) {
      out << (action->isSeparator() ? QStringLiteral("---") : QString(action->text()).remove(QLatin1Char('&')));
    }
    return out;
  };
  const auto fills = texts(*fill_menu);
  const auto adjustments = texts(*adjustment_menu);
  CHECK((fills == QStringList{QStringLiteral("Solid Color..."), QStringLiteral("Gradient..."),
                              QStringLiteral("Pattern...")}));
  CHECK(adjustments.contains(QStringLiteral("Channel Mixer...")));
  CHECK(texts(*panel_menu) == fills + QStringList{QStringLiteral("---")} + adjustments);
  CHECK(button->toolTip().startsWith(QStringLiteral("New Fill or Adjustment Layer")));

  // The panel's fill entry creates the fill layer like the Layer menu's (Solid Color asks for a color).
  bool picked = false;
  QTimer::singleShot(0, [&picked] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (auto* dialog = qobject_cast<QDialog*>(widget); dialog != nullptr && dialog->isVisible()) {
        picked = true;
        dialog->accept();
        return;
      }
    }
  });
  const auto layers_before = patchy::ui::MainWindowTestAccess::document(window).layers().size();
  panel_menu->actions().front()->trigger();
  QApplication::processEvents();
  CHECK(picked);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).layers().size() == layers_before + 1);
}

void ui_main_window_renders_color_controls() {
  auto&& [window, canvas] = ShownWindowFixture{};

  auto* foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  auto* background = window.findChild<QPushButton*>(QStringLiteral("backgroundColorButton"));
  CHECK(foreground != nullptr);
  CHECK(background != nullptr);
  CHECK(foreground->text() == QStringLiteral("FG"));
  CHECK(background->text() == QStringLiteral("BG"));
  CHECK(!foreground->text().contains('#'));
  CHECK(!background->text().contains('#'));
  CHECK(window.findChild<QWidget*>(QStringLiteral("swatchesDock")) == nullptr);
  CHECK(window.findChild<QToolButton*>(QStringLiteral("swatchesDockCollapseButton")) == nullptr);
  CHECK(window.findChildren<QPushButton*>(QStringLiteral("swatchButton")).isEmpty());
  CHECK(window.findChild<QWidget*>(QStringLiteral("paletteDock")) != nullptr);
  const QStringList expected_menus = {QStringLiteral("File"),   QStringLiteral("Edit"),   QStringLiteral("Image"),
                                      QStringLiteral("Layer"),  QStringLiteral("Type"),   QStringLiteral("Select"),
                                      QStringLiteral("Filter"), QStringLiteral("Plugins"), QStringLiteral("View"),
                                      QStringLiteral("Window"), QStringLiteral("Help")};
  // The Theme menu after Help stays hidden until a theme script adds commands.
  QStringList actual_menus;
  for (auto* action : window.menuBar()->actions()) {
    if (action->isVisible()) {
      actual_menus << action->text().remove('&');
    }
  }
  CHECK(actual_menus == expected_menus);
  CHECK(window.menuBar()->height() >= 30);
  // Frameless + custom chrome (badge, window buttons) exist only where Patchy draws its
  // own frame (Windows and Linux); macOS uses the native frame and must NOT have them.
  CHECK(window.windowFlags().testFlag(Qt::FramelessWindowHint) ==
        patchy::ui::MainWindow::use_custom_window_chrome());
  auto* app_badge = window.menuBar()->findChild<QLabel*>(QStringLiteral("patchyBadge"));
  auto* window_close = window.findChild<QToolButton*>(QStringLiteral("windowCloseButton"));
  if (patchy::ui::MainWindow::use_custom_window_chrome()) {
    CHECK(app_badge != nullptr);
    CHECK(app_badge->pixmap(Qt::ReturnByValue).isNull() == false);
    CHECK(window_close != nullptr);
    CHECK(window_close->mapTo(&window, QPoint(window_close->width(), 0)).x() >= window.width() - 1);
  } else {
    CHECK(app_badge == nullptr);
    CHECK(window_close == nullptr);
  }
  CHECK(window.findChild<QAction*>(QStringLiteral("workspaceHomeAction")) == nullptr);
  CHECK(window.findChild<QAction*>(QStringLiteral("helpHomepageAction")) == nullptr);
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  auto* filter_menu = window.findChild<QMenu*>(QStringLiteral("filterMenu"));
  CHECK(filter_menu != nullptr);
  QStringList filter_action_texts;
  const std::function<void(QMenu*)> collect_filter_actions = [&](QMenu* menu) {
    for (auto* action : menu->actions()) {
      if (action->isSeparator()) {
        continue;
      }
      if (auto* submenu = action->menu(); submenu != nullptr) {
        collect_filter_actions(submenu);
        continue;
      }
      auto text = action->text();
      text.remove('&');
      filter_action_texts << text;
    }
  };
  collect_filter_actions(filter_menu);
  CHECK(filter_action_texts.contains(QStringLiteral("Soft Glow")));
  CHECK(filter_action_texts.contains(QStringLiteral("Punchy Color")));
  CHECK(filter_action_texts.contains(QStringLiteral("Noir")));
  CHECK(filter_action_texts.contains(QStringLiteral("Cinematic Matte")));
  CHECK(filter_action_texts.contains(QStringLiteral("Vintage Fade")));
  CHECK(filter_action_texts.contains(QStringLiteral("Twirl")));
  CHECK(filter_action_texts.contains(QStringLiteral("Clouds")));
  CHECK(filter_action_texts.contains(QStringLiteral("Pixel Mosaic")));
  CHECK(filter_action_texts.contains(QStringLiteral("Unsharp Mask")));
  CHECK(filter_action_texts.contains(QStringLiteral("Motion Blur")));
  CHECK(filter_action_texts.contains(QStringLiteral("Color Halftone")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Brightness +24")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Contrast +25%")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Brightness")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Contrast")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Auto Tone")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Auto Contrast")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Auto Color")));
  CHECK(!filter_action_texts.contains(QStringLiteral("Desaturate")));
  for (auto* action : filter_menu->actions()) {
    CHECK(!action->isIconVisibleInMenu());
  }
  auto* adjustments_menu = window.findChild<QMenu*>(QStringLiteral("imageAdjustmentsMenu"));
  CHECK(adjustments_menu != nullptr);
  QStringList adjustment_action_texts;
  for (auto* action : adjustments_menu->actions()) {
    CHECK(!action->isIconVisibleInMenu());
    if (!action->isSeparator()) {
      auto text = action->text();
      text.remove('&');
      adjustment_action_texts << text;
    }
  }
  CHECK(adjustment_action_texts.contains(QStringLiteral("Brightness/Contrast...")));
  CHECK(adjustment_action_texts.contains(QStringLiteral("Auto Tone")));
  CHECK(adjustment_action_texts.contains(QStringLiteral("Auto Contrast")));
  CHECK(adjustment_action_texts.contains(QStringLiteral("Auto Color")));
  CHECK(adjustment_action_texts.contains(QStringLiteral("Auto All")));
  CHECK(!adjustment_action_texts.contains(QStringLiteral("Brightness...")));
  CHECK(!adjustment_action_texts.contains(QStringLiteral("Contrast...")));
  CHECK(window.findChild<QAction*>(QStringLiteral("imageAdjustBrightnessAction")) == nullptr);
  CHECK(window.findChild<QAction*>(QStringLiteral("imageAdjustContrastAction")) == nullptr);
  auto* new_adjustments_menu = window.findChild<QMenu*>(QStringLiteral("layerNewAdjustmentMenu"));
  CHECK(new_adjustments_menu != nullptr);
  CHECK(require_action(window, "layerNewLevelsAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewCurvesAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewHueSaturationAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewColorBalanceAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewInvertAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewPosterizeAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewThresholdAdjustmentAction") != nullptr);
  CHECK(require_action(window, "layerNewBrightnessContrastAdjustmentAction") != nullptr);
  CHECK(window.findChild<QToolButton*>(QStringLiteral("layerNewAdjustmentButton")) != nullptr);
  // The Layer menu stays short enough for a small browser viewport (wasm) by
  // grouping the new-layer, mask, and arrange sets into submenus; the direct
  // row bound keeps it from silently regrowing.
  auto* layer_menu = window.findChild<QMenu*>(QStringLiteral("layerMenu"));
  CHECK(layer_menu != nullptr);
  const auto layer_menu_rows = layer_menu->actions();
  CHECK(std::count_if(layer_menu_rows.begin(), layer_menu_rows.end(),
                      [](const QAction* action) { return !action->isSeparator(); }) <= 22);
  auto* layer_new_menu = window.findChild<QMenu*>(QStringLiteral("layerNewMenu"));
  CHECK(layer_new_menu != nullptr);
  CHECK(layer_new_menu->actions().contains(require_action(window, "layerNewAction")));
  CHECK(layer_new_menu->actions().contains(require_action(window, "layerNewFolderAction")));
  CHECK(layer_new_menu->actions().contains(require_action(window, "layerViaCopyAction")));
  CHECK(layer_new_menu->actions().contains(require_action(window, "layerViaCutAction")));
  auto* layer_mask_menu = window.findChild<QMenu*>(QStringLiteral("layerMaskMenu"));
  CHECK(layer_mask_menu != nullptr);
  for (const char* mask_action_name :
       {"layerAddMaskAction", "layerEditMaskAction", "layerMaskOverlayAction", "layerViewMaskAction",
        "layerLinkMaskAction", "layerDisableMaskAction", "layerInvertMaskAction", "layerApplyMaskAction",
        "layerDeleteMaskAction"}) {
    CHECK(layer_mask_menu->actions().contains(require_action(window, mask_action_name)));
  }
  auto* layer_arrange_menu = window.findChild<QMenu*>(QStringLiteral("layerArrangeMenu"));
  CHECK(layer_arrange_menu != nullptr);
  CHECK(layer_arrange_menu->actions().contains(require_action_by_text(window, QStringLiteral("Move Layer Up"))));
  // Image > Rotate & Flip and Layer > Rotate & Flip hold the turns and flips; Arrange keeps
  // only the stacking order and Align / Distribute.
  auto* layer_rotate_flip_menu = window.findChild<QMenu*>(QStringLiteral("layerRotateFlipMenu"));
  CHECK(layer_rotate_flip_menu != nullptr);
  CHECK(layer_menu->actions().contains(layer_rotate_flip_menu->menuAction()));
  for (const char* name : {"layerRotateClockwiseAction", "layerRotateCounterclockwiseAction", "layerRotate180Action"}) {
    CHECK(layer_rotate_flip_menu->actions().contains(require_action(window, name)));
    CHECK(!layer_arrange_menu->actions().contains(require_action(window, name)));
  }
  for (const char* text : {"Flip Layer Horizontal", "Flip Layer Vertical"}) {
    CHECK(layer_rotate_flip_menu->actions().contains(require_action_by_text(window, QLatin1String(text))));
    CHECK(!layer_arrange_menu->actions().contains(require_action_by_text(window, QLatin1String(text))));
  }
  auto* image_menu = window.findChild<QMenu*>(QStringLiteral("imageMenu"));
  auto* image_rotate_flip_menu = window.findChild<QMenu*>(QStringLiteral("imageRotateFlipMenu"));
  CHECK(image_menu != nullptr && image_rotate_flip_menu != nullptr);
  CHECK(image_menu->actions().contains(image_rotate_flip_menu->menuAction()));
  for (const char* name : {"imageRotateClockwiseAction", "imageRotateCounterclockwiseAction", "imageRotate180Action",
                           "imageRotateArbitraryAction", "imageFlipHorizontalAction", "imageFlipVerticalAction"}) {
    CHECK(image_rotate_flip_menu->actions().contains(require_action(window, name)));
    CHECK(!image_menu->actions().contains(require_action(window, name)));
  }
  CHECK(image_menu->actions().contains(require_action(window, "imageShiftSeamsAction")));
  // Captures for review: test-artifacts/menu_imageMenu.png and the three others.
  for (auto* menu : {image_menu, image_rotate_flip_menu, layer_menu, layer_rotate_flip_menu}) {
    menu->popup(window.mapToGlobal(QPoint(40, 40)));
    QApplication::processEvents();
    save_widget_artifact("menu_" + menu->objectName().toStdString(), *menu);
    menu->hide();
  }
  auto* feather_spin = window.findChild<QSpinBox*>(QStringLiteral("selectionFeatherSpin"));
  CHECK(feather_spin != nullptr);
  // Photoshop's 0..1000 px selection Feather.
  CHECK(feather_spin->maximum() == 1000);
  auto* feather_canvas = require_canvas(window);
  feather_canvas->set_selection_feather_radius(1000);
  CHECK(feather_canvas->selection_feather_radius() == 1000);
  feather_canvas->set_selection_feather_radius(5000);
  CHECK(feather_canvas->selection_feather_radius() == 1000);
  feather_canvas->set_selection_feather_radius(0);
  for (auto* button : window.findChildren<QPushButton*>()) {
    CHECK(button->text() != QStringLiteral("Select and Mask..."));
  }
  auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  CHECK(options_bar != nullptr);
  CHECK(options_bar->height() >= 36);
  auto* tool_palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  CHECK(tool_palette != nullptr);
  CHECK(tool_palette->width() <= 45);
  auto* marquee_button = window.findChild<QToolButton*>(QStringLiteral("marqueeToolButton"));
  CHECK(marquee_button != nullptr);
  CHECK(marquee_button->menu() != nullptr);
  CHECK(marquee_button->menu()->actions().size() == 4);  // Marquee, Elliptical, separator, Cycle
  CHECK(marquee_button->defaultAction() == require_action_by_text(window, QStringLiteral("Marquee")));
  auto* shape_button = window.findChild<QToolButton*>(QStringLiteral("shapeToolButton"));
  CHECK(shape_button != nullptr);
  CHECK(shape_button->menu() != nullptr);
  CHECK(shape_button->menu()->actions().size() == 7);  // Rect/Ellipse/Polygon/Line/Custom Shape + separator + Cycle
  CHECK(shape_button->defaultAction() == require_action_by_text(window, QStringLiteral("Rect")));

  save_widget_artifact("ui_main_window", window);
}

// GitHub issue 224: the footer's Quick Mask button shows Patchy's own icon (a framed
// window half tinted with the mask red; fully tinted when checked) instead of "QM"
// text, in both schemes; the action keeps its id, Q shortcut and tooltip.
void ui_tool_palette_quick_mask_button_shows_its_icon() {
  ensure_artifact_dir();
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* button = window.findChild<QToolButton*>(QStringLiteral("quickMaskButton"));
  auto* palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  auto* action = require_hotkey_action(window, QStringLiteral("select.quick_mask"));
  CHECK(button != nullptr);
  CHECK(palette != nullptr);
  if (button == nullptr || palette == nullptr || action == nullptr) {
    return;
  }
  CHECK(button->defaultAction() == action);
  CHECK(action->objectName() == QStringLiteral("selectQuickMaskAction"));
  CHECK(button->toolButtonStyle() == Qt::ToolButtonIconOnly);
  CHECK(button->iconSize() == QSize(22, 22));
  CHECK(!button->icon().isNull());
  CHECK(action->iconText() != QStringLiteral("QM"));
  CHECK(action->shortcut() == QKeySequence(Qt::Key_Q));
  CHECK(action->toolTip().contains(QStringLiteral("Quick Mask")));
  CHECK(action->toolTip().contains(QStringLiteral("(Q)")));

  // The whole button box, border included, sits inside the footer and is centered
  // under the well, inside the palette's right border (GitHub
  // issue 224: the box ran over the palette's right border and lost its bottom line).
  auto* footer = palette->findChild<QWidget*>(QStringLiteral("toolPaletteFooter"));
  CHECK(footer != nullptr);
  if (footer == nullptr) {
    return;
  }
  const auto check_placement = [&] {
    const auto box = button->geometry();
    CHECK(footer->rect().contains(box));
    CHECK(box.top() >= patchy::ui::ToolPaletteFooter::kWellHeight);
    // The footer's last column is the palette's 1 px right border.
    const int cell = std::min(footer->width(), patchy::ui::ToolPaletteFooter::kWidth) - 1;
    CHECK(std::abs(box.left() - (cell - 1 - box.right())) <= 1);
  };
  check_placement();

  // No footer control draws into the footer's left column or the two columns at its
  // right edge (the palette's 1 px border and the column beside it), so nothing
  // touches the toolbox border (GitHub issue 251: the swap glyph's arrow ended
  // beside it). Rendered at 100% and 150%.
  const auto check_edges_clear = [&](const std::string& artifact) {
    const auto background = patchy::ui::theme().tool_palette_bg;
    QList<QImage> renders;
    // The real palette around the footer, its right border included, for the shot.
    palette->repaint();
    renders << palette->grab(QRect(0, footer->geometry().top(), palette->width(), footer->height())).toImage();
    std::vector<int> touching_counts;
    {
      const int width = std::min(footer->width(), patchy::ui::ToolPaletteFooter::kWidth);
      for (const qreal scale : {1.0, 1.5}) {
        QPixmap rendered(QSize(qRound(footer->width() * scale), qRound(footer->height() * scale)));
        rendered.setDevicePixelRatio(scale);
        rendered.fill(background);
        footer->render(&rendered);
        const auto image = rendered.toImage();
        int touching = 0;
        for (int y = 0; y < image.height(); ++y) {
          const int clear_from = static_cast<int>(std::floor((width - 2) * scale));
          for (int x = 0; x < image.width(); x = x == 0 ? clear_from : x + 1) {
            const auto color = image.pixelColor(x, y);
            if (std::abs(color.red() - background.red()) > 6 || std::abs(color.green() - background.green()) > 6 ||
                std::abs(color.blue() - background.blue()) > 6) {
              ++touching;
            }
          }
        }
        renders << image;
        touching_counts.push_back(touching);
        if (touching != 0) {
          fprintf(stderr, "  footer %d px at %.1fx: %d edge pixels drawn\n", width, scale, touching);
        }
      }
    }
    save_stacked_artifact(artifact, renders);  // before the checks: the BEFORE shot of a failing run
    for (const int touching : touching_counts) {
      CHECK(touching == 0);
    }
  };

  // The swap glyph's inked gap to the foreground swatch on its left equals its gap
  // to the background swatch below it, and it keeps 2 px clear of the palette's
  // right border (GitHub issue 251, second pass: Seth asked for equal spacing).
  const auto check_swap_gaps = [&](const std::string& artifact) {
    auto* swap = footer->findChild<QWidget*>(QStringLiteral("colorSwapButton"));
    auto* foreground = footer->findChild<QWidget*>(QStringLiteral("foregroundColorButton"));
    auto* background_swatch = footer->findChild<QWidget*>(QStringLiteral("backgroundColorButton"));
    CHECK(swap != nullptr && foreground != nullptr && background_swatch != nullptr);
    if (swap == nullptr || foreground == nullptr || background_swatch == nullptr) {
      return;
    }
    const auto background = patchy::ui::theme().tool_palette_bg;
    QPixmap rendered(footer->size());
    rendered.setDevicePixelRatio(1.0);
    rendered.fill(background);
    footer->render(&rendered);
    const auto image = rendered.toImage();
    const auto box = swap->geometry();
    int left = std::numeric_limits<int>::max();
    int right = -1;
    int bottom = -1;
    for (int y = box.top(); y <= box.bottom(); ++y) {
      for (int x = box.left(); x <= box.right(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (std::abs(color.red() - background.red()) > 6 || std::abs(color.green() - background.green()) > 6 ||
            std::abs(color.blue() - background.blue()) > 6) {
          left = std::min(left, x);
          right = std::max(right, x);
          bottom = std::max(bottom, y);
        }
      }
    }
    CHECK(right >= 0);
    const int left_gap = left - foreground->geometry().right() - 1;
    const int bottom_gap = background_swatch->geometry().top() - bottom - 1;
    const int border_column = std::min(footer->width(), patchy::ui::ToolPaletteFooter::kWidth) - 1;
    const int border_clearance = border_column - right - 1;
    fprintf(stderr, "  swap glyph gaps: left %d, bottom %d, border clearance %d\n", left_gap, bottom_gap,
            border_clearance);
    // The upper-right corner of the well at 8x, so a single pixel shows.
    const QRect corner(foreground->geometry().right() - 3, 0, border_column + 1 - (foreground->geometry().right() - 3),
                       background_swatch->geometry().top() + 4);
    save_image_artifact(artifact, image.copy(corner).scaled(corner.size() * 8, Qt::IgnoreAspectRatio,
                                                            Qt::FastTransformation));
    CHECK(left_gap == bottom_gap);
    CHECK(left_gap >= 1);
    CHECK(border_clearance >= 2);
  };

  // Off and On are different drawings: On tints the whole window, so it has
  // clearly more mask-red pixels. The frame is icon ink in each scheme.
  const auto red_pixels = [](const QImage& image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (color.alpha() > 100 && color.red() > color.green() + 60 && color.red() > color.blue() + 40) {
          ++count;
        }
      }
    }
    return count;
  };
  const auto ink_pixels = [](const QImage& image, QColor ink) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (color.alpha() > 200 && std::abs(color.red() - ink.red()) < 24 && std::abs(color.green() - ink.green()) < 24 &&
            std::abs(color.blue() - ink.blue()) < 24) {
          ++count;
        }
      }
    }
    return count;
  };
  QList<QImage> strips;
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restorer(scheme);
    process_events_for(60);
    check_edges_clear(scheme == patchy::ui::ColorSchemePreference::Dark ? "ui_tool_palette_footer_edges_dark"
                                                                         : "ui_tool_palette_footer_edges_light");
    check_swap_gaps(scheme == patchy::ui::ColorSchemePreference::Dark ? "ui_tool_palette_swap_arrow_dark"
                                                                       : "ui_tool_palette_swap_arrow_light");
    const auto ink = patchy::ui::theme().icon_ink;
    const auto off = action->icon().pixmap(QSize(22, 22), QIcon::Normal, QIcon::Off).toImage();
    const auto on = action->icon().pixmap(QSize(22, 22), QIcon::Normal, QIcon::On).toImage();
    CHECK(!off.isNull());
    CHECK(!on.isNull());
    CHECK(off != on);
    CHECK(red_pixels(off) >= 20);
    CHECK(red_pixels(on) > red_pixels(off) + 30);
    CHECK(ink_pixels(off, ink) >= 20);
    CHECK(ink_pixels(on, ink) >= 20);
    // The icon's frame survives at 22 px and at 150%: its bottom edge is ink too.
    for (const qreal scale : {1.0, 1.5}) {
      QPixmap scaled(QSize(qRound(22 * scale), qRound(22 * scale)));
      scaled.setDevicePixelRatio(scale);
      scaled.fill(Qt::transparent);
      QPainter icon_painter(&scaled);
      action->icon().paint(&icon_painter, QRect(0, 0, 22, 22), Qt::AlignCenter, QIcon::Normal, QIcon::Off);
      icon_painter.end();
      const auto image = scaled.toImage();
      const auto lower_half = image.copy(0, image.height() / 2, image.width(), image.height() / 2);
      const auto upper_half = image.copy(0, 0, image.width(), image.height() / 2);
      CHECK(ink_pixels(lower_half, ink) >= ink_pixels(upper_half, ink) / 3);
    }

    // The checked box shows its accent border on all four sides, at 100% and 150%
    // (issue 224: the bottom line was cut off by the footer).
    action->setChecked(true);
    footer->repaint();
    const auto border = patchy::ui::theme().accent_border_bright;
    const auto near_border = [&border](QColor color) {
      return std::abs(color.red() - border.red()) <= 12 && std::abs(color.green() - border.green()) <= 12 &&
             std::abs(color.blue() - border.blue()) <= 12;
    };
    const auto box = button->geometry();
    QList<QImage> scaled_footers;
    for (const qreal scale : {1.0, 1.5}) {
      QPixmap rendered(QSize(qRound(footer->width() * scale), qRound(footer->height() * scale)));
      rendered.setDevicePixelRatio(scale);
      rendered.fill(patchy::ui::theme().tool_palette_bg);
      footer->render(&rendered);
      const auto image = rendered.toImage();
      const auto device = [scale](int logical) { return static_cast<int>(std::floor(logical * scale)); };
      const auto side_has_border = [&](int x0, int y0, int x1, int y1) {
        for (int y = std::max(0, y0); y <= std::min(image.height() - 1, y1); ++y) {
          for (int x = std::max(0, x0); x <= std::min(image.width() - 1, x1); ++x) {
            if (near_border(image.pixelColor(x, y))) {
              return true;
            }
          }
        }
        return false;
      };
      const int cx = device(box.center().x());
      const int cy = device(box.center().y());
      const int pad = scale > 1.0 ? 1 : 0;
      CHECK(side_has_border(cx, device(box.top()) - pad, cx, device(box.top()) + pad + 1));
      CHECK(side_has_border(cx, device(box.bottom()) - pad, cx, device(box.bottom() + 1) - 1 + pad));
      CHECK(side_has_border(device(box.left()) - pad, cy, device(box.left()) + pad + 1, cy));
      CHECK(side_has_border(device(box.right()) - pad, cy, device(box.right() + 1) - 1 + pad, cy));
      scaled_footers << image;
    }
    action->setChecked(false);
    footer->repaint();

    // The footer as it sits under the tools, unchecked then checked, plus the
    // checked footer at 150%.
    const auto footer_rect = QRect(0, std::max(0, palette->height() - 110), palette->width(), 110);
    palette->repaint();
    const auto unchecked = palette->grab(footer_rect).toImage();
    action->setChecked(true);
    palette->repaint();
    const auto checked = palette->grab(footer_rect).toImage();
    action->setChecked(false);
    const auto& hi_dpi = scaled_footers.back();
    QImage row(unchecked.width() * 2 + hi_dpi.width() + 16, std::max(unchecked.height(), hi_dpi.height()),
               QImage::Format_ARGB32);
    row.fill(patchy::ui::theme().tool_palette_bg);
    QPainter painter(&row);
    painter.drawImage(0, row.height() - unchecked.height(), unchecked);
    painter.drawImage(unchecked.width() + 8, row.height() - checked.height(), checked);
    painter.drawImage(unchecked.width() * 2 + 16, row.height() - hi_dpi.height(), hi_dpi);
    painter.end();
    strips << row;
  }
  save_stacked_artifact("ui_tool_palette_quick_mask_icon", strips);
}

void ui_tool_palette_overflow_hides_quick_mask_before_swatches() {
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto setup = shrink_window_until_tool_palette_overflows(window);

  // The footer (color well, Quick Mask) is pinned to the bottom and never
  // overflows: a short window folds the tools above it into the extension and
  // the extension button sits above the footer, whole and unclipped.
  CHECK(setup.quick_mask->isVisible());
  CHECK(setup.foreground->isVisible());
  CHECK(setup.background->isVisible());
  CHECK(setup.palette->width() <= 45);
  auto* footer = setup.palette->findChild<QWidget*>(QStringLiteral("toolPaletteFooter"));
  CHECK(footer != nullptr);
  if (footer != nullptr) {
    CHECK(footer->geometry().bottom() >= setup.palette->height() - 6);
    // Qt lets the extension button run 2 px into the margin; the well's
    // controls start below that.
    CHECK(setup.extension->geometry().bottom() <= footer->geometry().top() + 2);
    CHECK(setup.extension->geometry().bottom() < footer->geometry().top() + setup.foreground->geometry().top());
    CHECK(setup.extension->geometry().top() >= 0);
    CHECK(setup.extension->height() >= 12);
    CHECK(setup.palette->rect().contains(setup.extension->geometry()));
    // The swatches overlap foreground-over-background inside the 43 px well.
    const auto fg = setup.foreground->geometry();
    const auto bg = setup.background->geometry();
    CHECK(fg.intersects(bg));
    CHECK(fg.left() < bg.left() && fg.top() < bg.top());
    CHECK(bg.right() < patchy::ui::ToolPaletteFooter::kWidth);
  }
  save_widget_artifact("ui_tool_palette_overflow_pinned_footer", window);
}

// GitHub issues 126 and 124: after a window grows and shrinks again (a maximize and
// restore, a panel expanding), the extension chevron must still sit whole above the footer
// and never over a tool, and it must be visible whenever tools overflow.
void ui_tool_palette_extension_survives_resize_cycles() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);
  auto* footer = setup.palette->findChild<QWidget*>(QStringLiteral("toolPaletteFooter"));
  CHECK(footer != nullptr);
  if (footer == nullptr) {
    return;
  }
  const auto check_state = [&](const char* stage) {
    QApplication::processEvents();
    process_events_for(30);
    bool any_tool_hidden = false;
    for (auto* button : setup.palette->findChildren<QToolButton*>()) {
      if (button != setup.extension && !footer->isAncestorOf(button) && button->isHidden()) {
        any_tool_hidden = true;
      }
    }
    if (any_tool_hidden && !setup.extension->isVisible()) {
      std::printf("  %s: tools overflow but the extension button is hidden\n", stage);
      CHECK(setup.extension->isVisible());
    }
    if (!setup.extension->isVisible()) {
      return;
    }
    const auto ext = setup.extension->geometry();
    if (ext.bottom() > footer->geometry().top() + 2 || ext.top() < 0) {
      std::printf("  %s: extension %d..%d vs footer top %d\n", stage, ext.top(), ext.bottom(), footer->geometry().top());
    }
    CHECK(ext.bottom() <= footer->geometry().top() + 2);
    CHECK(ext.top() >= 0);
    for (auto* button : setup.palette->findChildren<QToolButton*>()) {
      if (button == setup.extension || footer->isAncestorOf(button) || !button->isVisible()) {
        continue;
      }
      if (ext.intersects(button->geometry())) {
        std::printf("  %s: extension overlaps %s\n", stage, button->defaultAction() != nullptr
                        ? button->defaultAction()->text().toUtf8().constData() : "a button");
      }
      CHECK(!ext.intersects(button->geometry()));
    }
  };
  check_state("short");
  const auto short_size = window.size();
  for (int cycle = 0; cycle < 2; ++cycle) {
    window.resize(1180, 1000);  // a maximize
    check_state("tall");
    window.resize(short_size);  // and its restore
    check_state("short again");
  }
  window.resize(short_size.width(), short_size.height() - 60);  // a panel expanding below
  check_state("shorter");
  window.resize(short_size);
  check_state("short once more");
}

// GitHub issue 241 follow-up: opening and closing the tool palette's extra columns
// narrows and widens the canvas, and the document stays centered both ways.
void ui_tool_palette_expansion_keeps_the_document_centered() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  patchy::ui::MainWindowTestAccess::create_document(window, 120, 80);
  QApplication::processEvents();
  const auto setup = shrink_window_until_tool_palette_overflows(window);
  auto* canvas = require_canvas(window);
  canvas->set_view_zoom_centered(1.0);
  QApplication::processEvents();
  const auto centered = [canvas] {
    const auto position = canvas->widget_position_f(QPointF(60.0, 40.0));
    const auto center = canvas->view_content_rect().center();
    return std::abs(position.x() - center.x()) <= 1.0 && std::abs(position.y() - center.y()) <= 1.0;
  };
  CHECK(centered());
  const auto collapsed_width = canvas->width();
  setup.extension->click();
  CHECK(process_events_until([&] { return canvas->width() < collapsed_width; }));
  QApplication::processEvents();
  CHECK(centered());
  setup.extension->click();
  CHECK(process_events_until([&] { return canvas->width() == collapsed_width; }));
  QApplication::processEvents();
  CHECK(centered());
}

void ui_tool_palette_extension_button_expands_palette() {
  patchy::ui::MainWindow window;
  // The expanded geometry is otherwise applied through the ~200ms main-window
  // widget animator; disable it so one event-loop settle suffices.
  window.setAnimated(false);
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);
  CHECK(setup.quick_mask->isVisible());  // the footer never overflows

  const auto rendered = [](const QIcon& icon) { return icon.pixmap(QSize(16, 16)).toImage(); };
  // The arrow points where the expansion goes: right while collapsed, left once
  // the extra column is open (GitHub issue 122).
  CHECK(rendered(setup.extension->icon()) == rendered(patchy::ui::themed_svg_icon(QStringLiteral("chevron-right"))));
  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));
  CHECK(rendered(setup.extension->icon()) == rendered(patchy::ui::themed_svg_icon(QStringLiteral("chevron-left"))));
  CHECK(setup.foreground->isVisible());
  CHECK(setup.background->isVisible());
  CHECK(setup.quick_mask->isVisible());
  // The reservation controller widens the palette's slot so the expansion
  // never overlays the canvas.
  CHECK(process_events_until(
      [&] { return !window.centralWidget()->geometry().intersects(setup.palette->geometry()); }));
  save_widget_artifact("ui_tool_palette_overflow_expanded", window);

  // Stock Qt collapses the expansion half a second after the pointer leaves
  // the bar; the palette keeps it open until it is explicitly toggled closed.
  QEvent leave_event(QEvent::Leave);
  QApplication::sendEvent(setup.palette, &leave_event);
  process_events_for(700);
  CHECK(setup.palette->width() > 45);
  CHECK(setup.quick_mask->isVisible());

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() <= 45; }));
  CHECK(setup.quick_mask->isVisible());  // the footer never overflows
  CHECK(setup.foreground->isVisible());
}

// GitHub issues 121 and 124 probes. Expanding the palette into extra columns
// must keep the first column's buttons exactly where the collapsed column had
// them (a 1 px shift of Move, Crop, Brush and Eraser was reported) and must
// reserve only the columns it fills (a third, empty column was reported), and
// both must hold across window resizes while the expansion stays open.
void ui_tool_palette_expansion_keeps_columns_tight_and_aligned() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);
  auto* footer = setup.palette->findChild<QWidget*>(QStringLiteral("toolPaletteFooter"));
  CHECK(footer != nullptr);
  if (footer == nullptr) {
    return;
  }
  const auto tool_buttons = [&] {
    std::vector<QToolButton*> buttons;
    for (auto* button : setup.palette->findChildren<QToolButton*>()) {
      if (button != setup.extension && !footer->isAncestorOf(button) && button->isVisible()) {
        buttons.push_back(button);
      }
    }
    return buttons;
  };
  const auto name_of = [](QToolButton* button) {
    return button->defaultAction() != nullptr ? button->defaultAction()->text().toUtf8() : QByteArray("a button");
  };
  std::map<QToolButton*, QRect> collapsed;
  for (auto* button : tool_buttons()) {
    collapsed[button] = button->geometry();
  }
  CHECK(!collapsed.empty());

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));
  process_events_for(80);

  const auto check_columns = [&](const char* stage) {
    QApplication::processEvents();
    process_events_for(80);
    int max_right = 0;
    int moved = 0;
    for (auto* button : tool_buttons()) {
      max_right = std::max(max_right, button->geometry().right());
      const auto it = collapsed.find(button);
      if (it == collapsed.end() || button->geometry().x() >= it->second.x() + it->second.width()) {
        continue;  // a button that moved to an extra column (a shorter window needs more of them)
      }
      if (it->second.x() != button->geometry().x() || it->second.width() != button->geometry().width()) {
        ++moved;
        std::printf("  %s: %s was %dx%d at x=%d, now %dx%d at x=%d", stage, name_of(button).constData(),
                    it->second.width(), it->second.height(), it->second.x(), button->width(), button->height(),
                    button->geometry().x());
        std::puts("");
      }
    }
    const int slack = setup.palette->width() - max_right;
    std::printf("  %s: palette width %d, rightmost tool edge %d, slack %d, extension checked %d", stage,
                setup.palette->width(), max_right, slack, static_cast<int>(setup.extension->isChecked()));
    std::puts("");
    CHECK(moved == 0);
    CHECK(slack < 40);
  };
  check_columns("expanded");
  const auto short_size = window.size();
  window.resize(short_size.width(), short_size.height() + 24);
  check_columns("taller");
  window.resize(short_size.width(), short_size.height() - 80);
  check_columns("shorter");
  window.resize(short_size);
  check_columns("short again");
  window.resize(1180, 1000);
  check_columns("tall");
  window.resize(short_size);
  check_columns("short once more");
}

void ui_tool_palette_expansion_sticky_after_tool_pick() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));
  CHECK(process_events_until(
      [&] { return !window.centralWidget()->geometry().intersects(setup.palette->geometry()); }));

  // Picking a palette item keeps the expansion open: an auto-collapse here ate
  // the first click of the Zoom button's double-click, and the reserved-width
  // layout means the open expansion costs the canvas nothing it was not
  // already paying.
  auto* eraser_button = window.findChild<QAbstractButton*>(QStringLiteral("eraserToolButton"));
  CHECK(eraser_button != nullptr);
  eraser_button->click();
  process_events_for(60);
  CHECK(setup.palette->width() > 45);
  CHECK(setup.quick_mask->isVisible());
  CHECK(require_action(window, "toolEraserAction")->isChecked());
  CHECK(!window.centralWidget()->geometry().intersects(setup.palette->geometry()));

  // The extension button stays the explicit way to close the expansion, and
  // closing releases the reserved width.
  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() <= 45; }));
  CHECK(setup.palette->minimumWidth() == 43);
  CHECK(setup.quick_mask->isVisible());  // the footer never overflows
  CHECK(setup.foreground->isVisible());
}

// Regression: with collapse-on-pick, the first click of a double-click on the
// expanded Zoom button closed the expansion, the button moved out from under
// the pointer, and the second click fell through to whatever was underneath.
void ui_tool_palette_expanded_zoom_double_click_sets_actual_pixels() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom_centered(2.0);
  CHECK(canvas->zoom() == 2.0);
  const auto setup = shrink_window_until_tool_palette_overflows(window);

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));

  auto* zoom_button = window.findChild<QToolButton*>(QStringLiteral("zoomToolButton"));
  CHECK(zoom_button != nullptr);
  CHECK(zoom_button->isVisible());
  const QPoint center(zoom_button->width() / 2, zoom_button->height() / 2);
  click_widget_like_a_user(*zoom_button, center);
  // Give any (formerly fatal) deferred collapse a chance to run between the
  // two clicks, the way the double-click interval does for a real user.
  process_events_for(60);
  CHECK(setup.palette->width() > 45);
  CHECK(zoom_button->isVisible());
  send_double_click(*zoom_button, center);
  CHECK(canvas->zoom() == 1.0);
  CHECK(setup.palette->width() > 45);
}

// GitHub issue 88: with the main-window animator on (the default outside these
// tests), collapsing the expansion on Qt 6.11 left the buttons where the wide
// bar had centered them. Only a build against that Qt fails here without the
// fix (the Linux remote suite runs on it); Qt 6.8.3 pins the animation
// hand-back instead.
void ui_tool_palette_animated_collapse_realigns_buttons() {
  patchy::ui::MainWindow window;
  CHECK(window.isAnimated());
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));
  CHECK(process_events_until(
      [&] { return !window.centralWidget()->geometry().intersects(setup.palette->geometry()); }));
  process_events_for(400);
  CHECK(window.isAnimated());

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() <= 45; }));
  process_events_for(400);
  CHECK(window.isAnimated());
  CHECK(setup.palette->width() <= 45);
  CHECK(!window.centralWidget()->geometry().intersects(setup.palette->geometry()));
  int visible_children = 0;
  for (auto* child : setup.palette->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!child->isVisible()) {
      continue;
    }
    ++visible_children;
    CHECK(child->geometry().left() >= 0);
    CHECK(child->geometry().right() < setup.palette->width());
  }
  CHECK(visible_children > 10);
}

void ui_tool_palette_expansion_collapses_when_window_fits_again() {
  patchy::ui::MainWindow window;
  window.setAnimated(false);
  show_window(window);
  const auto setup = shrink_window_until_tool_palette_overflows(window);

  setup.extension->click();
  CHECK(process_events_until([&] { return setup.palette->width() > 45; }));

  // Growing the window until everything fits leaves the expansion nothing to
  // reveal; the reservation controller closes it and releases the minimum.
  window.resize(window.width(), setup.fits_height + 24);
  CHECK(process_events_until([&] { return setup.palette->width() <= 45; }));
  CHECK(process_events_until([&] { return !setup.extension->isVisible(); }));
  CHECK(setup.palette->minimumWidth() == 43);
  CHECK(setup.quick_mask->isVisible());
}

// Dissolve's dither threshold is a pure function of the document coordinate,
// which is exactly what the dirty-rect patch machinery needs: rendering a
// sub-rect must produce the same pixels as the same region of a full render.
// A stateful or scanline-counted noise field would pass every core unit test
// and still crawl under the canvas as the user pans.
void ui_dissolve_clipped_render_matches_full_render() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::black)));
  auto& top = document.add_pixel_layer(
      "Dissolve", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  top.set_blend_mode(patchy::BlendMode::Dissolve);
  top.set_opacity(0.5F);

  const auto full = patchy::ui::qimage_from_document(document, true);
  const std::array<QRect, 4> patches{QRect(0, 0, 71, 53), QRect(71, 0, 89, 53), QRect(0, 53, 71, 67),
                                     QRect(71, 53, 89, 67)};
  int painted = 0;
  for (const auto& patch : patches) {
    const auto clipped = patchy::ui::qimage_from_document_rect(document, patch, true);
    CHECK(clipped.width() == patch.width());
    CHECK(clipped.height() == patch.height());
    for (int y = 0; y < patch.height(); ++y) {
      for (int x = 0; x < patch.width(); ++x) {
        const auto expected = full.pixelColor(patch.x() + x, patch.y() + y);
        CHECK(clipped.pixelColor(x, y) == expected);
        // All or nothing, never a blended grey.
        CHECK(expected.red() == 0 || expected.red() == 255);
        painted += expected.red() == 255 ? 1 : 0;
      }
    }
  }
  // Roughly half of 160x120 dithered on.
  CHECK(painted > 9000);
  CHECK(painted < 10500);
}

void ui_window_force_refresh_action_rebuilds_cache() {
  patchy::Document document(180, 130, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(180, 130, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Blue Block",
                      solid_pixels(44, 28, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  layer.set_bounds(patchy::Rect{42, 38, 44, 28});
  const auto expected = patchy::ui::qimage_from_document(document, true);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Force Refresh"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* action = require_action(window, "windowForceRefreshAction");
  CHECK(action->isEnabled());
  CHECK(action->shortcuts().contains(QKeySequence(Qt::Key_F5)));

  const auto before = canvas->render_cache_diagnostics();
  action->trigger();
  QApplication::processEvents();
  const auto after = canvas->render_cache_diagnostics();
  CHECK(after.full_refreshes == before.full_refreshes + 1);
  CHECK(after.forced_refreshes == before.forced_refreshes + 1);

  CHECK(color_close(canvas_pixel(*canvas, QPoint(48, 44)), expected.pixelColor(48, 44), 0));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(16, 16)), expected.pixelColor(16, 16), 0));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Forced refresh"));
  save_widget_artifact("ui_window_force_refresh", window);
}

void ui_canvas_ignores_opaque_psd_flat_cache_for_first_paint_transparency() {
  patchy::Document document(40, 30, patchy::PixelFormat::rgb8());
  auto layer_pixels = solid_pixels(40, 30, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(layer_pixels, QRect(16, 12, 12, 10), QColor(230, 20, 30, 255));
  document.add_pixel_layer("Transparent Layer", std::move(layer_pixels));

  auto flat_composite = solid_pixels(40, 30, patchy::PixelFormat::rgb8(), Qt::black);
  fill_pixel_rect(flat_composite, QRect(16, 12, 12, 10), QColor(230, 20, 30));
  document.metadata().psd_flat_composite = std::move(flat_composite);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(140, 100);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(canvas, QPoint(2, 2)), QColor(188, 188, 188), 1));
  CHECK(color_close(canvas_pixel(canvas, QPoint(14, 2)), QColor(236, 236, 236), 1));
  CHECK(color_close(canvas_pixel(canvas, QPoint(18, 14)), QColor(230, 20, 30), 1));
  CHECK(canvas.render_cache_diagnostics().full_refreshes == 1);
}

void ui_top_menu_items_highlight_on_hover() {
  auto&& [window, canvas] = ShownWindowFixture{};

  auto* file_menu = window.menuBar()->actions().front()->menu();
  CHECK(file_menu != nullptr);
  auto* open_action = require_action(window, "fileOpenAction");
  CHECK(file_menu->actions().contains(open_action));

  file_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  const auto open_rect = file_menu->actionGeometry(open_action);
  CHECK(open_rect.isValid());
  const QPoint sample_point(open_rect.left() + 8, open_rect.center().y());
  const auto idle_color = file_menu->grab().toImage().pixelColor(sample_point);

  send_mouse(*file_menu, QEvent::MouseMove, open_rect.center(), Qt::NoButton, Qt::NoButton);
  if (file_menu->activeAction() != open_action) {
    file_menu->setActiveAction(open_action);
    QApplication::processEvents();
  }

  const auto hover_color = file_menu->grab().toImage().pixelColor(sample_point);
  CHECK(color_close(idle_color, QColor(58, 58, 58), 6));
  CHECK(color_close(hover_color, QColor(78, 111, 149), 6));
  CHECK(!color_close(idle_color, hover_color, 10));
  file_menu->close();
}

void ui_save_as_dialog_lists_recent_files() {
  ensure_artifact_dir();
  const auto first_path =
      QFileInfo(QStringLiteral("test-artifacts/recent-save-target.psd")).absoluteFilePath();
  const auto second_path =
      QFileInfo(QStringLiteral("test-artifacts/recent-save-backup.png")).absoluteFilePath();
  {
    QFile first(first_path);
    CHECK(first.open(QIODevice::WriteOnly));
    CHECK(first.write("patchy psd placeholder") > 0);
    QFile second(second_path);
    CHECK(second.open(QIODevice::WriteOnly));
    CHECK(second.write("patchy png placeholder") > 0);
  }

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{first_path, second_path});
    settings.sync();
  }

  auto&& [window, canvas] = ShownWindowFixture{};

  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  // The filter row leads the menu; the scrolling file list follows it.
  CHECK(recent_menu->actions().size() >= 2);
  CHECK(recent_menu->actions()[0]->objectName() == QStringLiteral("fileOpenRecentFilterAction"));
  CHECK(recent_menu->actions()[1]->objectName() == QStringLiteral("fileOpenRecentListAction"));
  CHECK(recent_menu_paths(*recent_menu) == (QStringList{first_path, second_path}));
  auto* first_row = recent_menu_list_item(*recent_menu, first_path);
  CHECK(first_row != nullptr);
  CHECK(first_row->text() == QFileInfo(first_path).fileName());
  CHECK(first_row->toolTip() == QDir::toNativeSeparators(first_path));

  auto* save_as_action = require_action(window, "fileSaveAsAction");
  CHECK(save_as_action->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("saveAsRecentFileNameCombo"));
    CHECK(combo != nullptr);
    CHECK(combo->isEditable());
    CHECK(combo->count() == 2);
    CHECK(combo->itemText(0) == first_path);
    CHECK(combo->itemData(0).toString() == first_path);
    CHECK(combo->itemData(0, Qt::ToolTipRole).toString() == first_path);
    CHECK(combo->itemText(1) == second_path);
    CHECK(combo->itemData(1).toString() == second_path);
    combo->setCurrentIndex(1);
    QApplication::processEvents();
    const auto selected_files = dialog->selectedFiles();
    CHECK(!selected_files.isEmpty());
    CHECK(QFileInfo(selected_files.first()).absoluteFilePath() == second_path);
    saw_dialog = true;
    dialog->reject();
  }));
  save_as_action->trigger();
  CHECK(saw_dialog);
}

void ui_open_recent_lists_every_file_in_one_scrolling_list() {
  ensure_artifact_dir();
  QStringList recent_files;
  for (int i = 0; i < 505; ++i) {
    const auto path =
        QFileInfo(QStringLiteral("test-artifacts/recent-file-%1.psd").arg(i, 3, 10, QLatin1Char('0')))
            .absoluteFilePath();
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write("patchy recent placeholder") > 0);
    recent_files << path;
  }

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }

  auto&& [window, canvas] = ShownWindowFixture{};

  // One list of every entry (the persisted cap is 500, GitHub issue 793), no paged submenus and no
  // per-file menu rows: the menu stays a compact box beside the File menu.
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  auto* list = recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList"));
  CHECK(list != nullptr);
  const auto all_paths = recent_menu_paths(*recent_menu);
  CHECK(all_paths.size() == 500);
  for (int i = 0; i < all_paths.size(); ++i) {
    CHECK(all_paths[i] == recent_files[i]);
  }
  CHECK(!all_paths.contains(recent_files[500]));
  for (auto* action : recent_menu->actions()) {
    CHECK(action->menu() == nullptr);
    CHECK(action->data().toString().isEmpty());
  }
  CHECK(recent_menu->actions().contains(require_action(window, "fileClearRecentAction")));

  recent_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  CHECK(list->isVisible());
  CHECK(list->verticalScrollBar()->maximum() > 0);  // the rest scroll
  CHECK(list->height() <= 12 * 40 + 14);
  CHECK(recent_menu->width() <= 640);
  if (auto* screen = QApplication::primaryScreen(); screen != nullptr) {
    CHECK(recent_menu->height() <= screen->availableGeometry().height());
  }
  save_widget_artifact("ui_open_recent_scrolling_list", *recent_menu);

  // Right-click on a row offers the shared recent-entry context menu.
  QApplication::clipboard()->clear();
  auto* older_row = recent_menu_list_item(*recent_menu, recent_files[50]);
  CHECK(older_row != nullptr);
  list->scrollToItem(older_row);
  QApplication::processEvents();
  bool saw_context_menu = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* copy_action = find_menu_action_by_text(*menu, QStringLiteral("Copy File Path"));
      CHECK(copy_action != nullptr);
      CHECK(copy_action->objectName() == QStringLiteral("recentFileCopyPathAction"));
      copy_action->trigger();
      menu->close();
      saw_context_menu = true;
      return;
    }
    CHECK(false);
  }));
  const auto context_point = list->visualItemRect(older_row).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(list->viewport(), &context_event);
  QApplication::processEvents();
  CHECK(saw_context_menu);
  CHECK(QApplication::clipboard()->text() == QDir::toNativeSeparators(recent_files[50]));

  // A click opens the row; a vanished file reports it and leaves the list.
  recent_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  list = recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList"));
  CHECK(list != nullptr);
  older_row = recent_menu_list_item(*recent_menu, recent_files[50]);
  CHECK(older_row != nullptr);
  list->scrollToItem(older_row);
  QApplication::processEvents();
  CHECK(QFile::remove(recent_files[50]));
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualItemRect(older_row).center());
  QApplication::processEvents();  // the deferred open fires
  QApplication::processEvents();
  CHECK(!recent_menu->isVisible());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Recent file is missing"));
  const auto refreshed_paths = recent_menu_paths(*recent_menu);
  CHECK(refreshed_paths.size() == 499);
  CHECK(!refreshed_paths.contains(recent_files[50]));
}

void ui_open_recent_filter_narrows_entries_and_opens_first_match() {
  ensure_artifact_dir();
  QStringList recent_files;
  for (int i = 0; i < 120; ++i) {
    const bool beta = (i % 2) == 1;
    const auto pattern = beta ? QStringLiteral("test-artifacts/recent-filter-beta-%1.png")
                              : QStringLiteral("test-artifacts/recent-filter-alpha-%1.psd");
    const auto path = QFileInfo(pattern.arg(i, 3, 10, QLatin1Char('0'))).absoluteFilePath();
    if (i == 1 || i == 3) {
      // Enter opens these for real, so they must be loadable images.
      QImage image(48, 32 + i, QImage::Format_RGB32);
      image.fill(QColor(90, 150, 210));
      CHECK(image.save(path));
    } else {
      QFile file(path);
      CHECK(file.open(QIODevice::WriteOnly));
      CHECK(file.write("patchy recent placeholder") > 0);
    }
    recent_files << path;
  }

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), recent_files);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);

  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  CHECK(!recent_menu->actions().isEmpty());
  auto* filter_action = recent_menu->actions().front();
  CHECK(filter_action->objectName() == QStringLiteral("fileOpenRecentFilterAction"));
  auto* filter_edit = recent_menu->findChild<QLineEdit*>(QStringLiteral("fileOpenRecentFilterEdit"));
  CHECK(filter_edit != nullptr);
  auto* list = recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList"));
  CHECK(list != nullptr);

  recent_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  CHECK(filter_edit->text().isEmpty());
  const auto list_height = list->height();
  const auto menu_size = recent_menu->size();

  // Baseline: every entry, newest first and highlighted.
  CHECK(recent_menu_paths(*recent_menu).size() == 120);
  CHECK(list->currentRow() == 0);

  // Typing narrows to matches from the whole list without resizing the menu.
  filter_edit->setText(QStringLiteral("beta"));
  QApplication::processEvents();
  const auto filtered = recent_menu_paths(*recent_menu);
  CHECK(filtered.size() == 60);
  for (const auto& path : filtered) {
    CHECK(path.contains(QStringLiteral("beta")));
  }
  CHECK(filtered.front() == recent_files[1]);
  CHECK(filtered.contains(recent_files[119]));
  CHECK(list->currentRow() == 0);
  CHECK(list->height() == list_height);
  CHECK(recent_menu->size() == menu_size);

  // Space-separated words AND together, matching case-insensitively.
  filter_edit->setText(QStringLiteral("BETA 003"));
  QApplication::processEvents();
  CHECK(recent_menu_paths(*recent_menu) == QStringList{recent_files[3]});

  // Arrow keys move the list highlight while the edit keeps focus.
  filter_edit->setText(QStringLiteral("beta"));
  QApplication::processEvents();
  send_key(*filter_edit, Qt::Key_Down);
  CHECK(list->currentRow() == 1);
  CHECK(list->currentItem()->data(patchy::ui::kRecentPathRole).toString() == recent_files[3]);
  send_key(*filter_edit, Qt::Key_Up);
  CHECK(list->currentRow() == 0);

  // No matches: only the inert placeholder row shows.
  filter_edit->setText(QStringLiteral("zzz-no-such-file"));
  QApplication::processEvents();
  CHECK(recent_menu_paths(*recent_menu).isEmpty());
  CHECK(list->count() == 1);
  CHECK(list->item(0)->text() == QStringLiteral("No matching recent files"));
  CHECK(list->item(0)->flags() == Qt::NoItemFlags);
  CHECK(list->height() == list_height);

  // Right-click on the filter row or the placeholder must not open the context menu.
  const auto filter_point = recent_menu->actionGeometry(filter_action).center();
  QContextMenuEvent filter_context_event(QContextMenuEvent::Mouse, filter_point,
                                         recent_menu->mapToGlobal(filter_point));
  QApplication::sendEvent(recent_menu, &filter_context_event);
  const auto placeholder_point = list->visualItemRect(list->item(0)).center();
  QContextMenuEvent placeholder_context_event(QContextMenuEvent::Mouse, placeholder_point,
                                              list->viewport()->mapToGlobal(placeholder_point));
  QApplication::sendEvent(list->viewport(), &placeholder_context_event);
  QApplication::processEvents();
  CHECK(!top_level_widget_exists(QStringLiteral("recentFileContextMenu")));

  // Clearing the filter restores every entry.
  filter_edit->clear();
  QApplication::processEvents();
  CHECK(recent_menu_paths(*recent_menu).size() == 120);
  CHECK(recent_menu_paths(*recent_menu).front() == recent_files[0]);

  // Enter opens the highlighted row: the second beta match, a real 48 x 35 PNG.
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  CHECK(tabs->count() == 0);
  filter_edit->setText(QStringLiteral("beta"));
  QApplication::processEvents();
  send_key(*filter_edit, Qt::Key_Down);
  send_key(*filter_edit, Qt::Key_Return);
  QApplication::processEvents();  // the deferred open fires
  QApplication::processEvents();
  CHECK(!recent_menu->isVisible());
  CHECK(tabs->count() == 1);
  auto* info = window.findChild<QLabel*>(QStringLiteral("documentInfoLabel"));
  CHECK(info != nullptr);
  CHECK(info->text().contains(QStringLiteral("48 x 35 px")));
}

// The Open dialog comes back on the format row picked last time instead of the
// all-formats row (GitHub issue 114). Nothing is picked here, so the test seeds
// the remembered row itself and checks the dialog honors it.
void ui_open_dialog_remembers_last_filter() {
  SettingsValueRestorer filter_restorer(QStringLiteral("lastOpenFilter"));
  patchy::ui::app_settings().remove(QStringLiteral("lastOpenFilter"));
  auto&& [window, canvas] = ShownWindowFixture{};
  QStringList rows;
  QString selected_first;
  QString selected_second;
  const auto open_and_read = [&](QString* selected) {
    bool answered = false;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, [&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
      if (dialog == nullptr || !dialog->isVisible()) {
        return;
      }
      poll.stop();
      rows = dialog->nameFilters();
      *selected = dialog->selectedNameFilter();
      answered = true;
      dialog->reject();
    });
    poll.start();
    require_action(window, "fileOpenAction")->trigger();
    process_events_until([&] { return answered; }, 10000);
    poll.stop();
    CHECK(answered);
  };
  open_and_read(&selected_first);
  CHECK(rows.size() > 2);
  if (rows.size() <= 2) {
    return;
  }
  // Without a remembered row the all-formats row leads.
  CHECK(selected_first == rows.front());
  // The rows run A to Z (issue 270), so the remembered row is found by its text, not
  // its position: TIFF sits near the end of the list.
  QString tiff_row;
  for (const auto& row : rows) {
    if (row.startsWith(QStringLiteral("TIFF Image"))) {
      tiff_row = row;
    }
  }
  CHECK(!tiff_row.isEmpty());
  patchy::ui::app_settings().setValue(QStringLiteral("lastOpenFilter"), tiff_row);
  open_and_read(&selected_second);
  CHECK(selected_second == tiff_row);
  // A cancelled dialog leaves the remembered row alone.
  CHECK(patchy::ui::app_settings().value(QStringLiteral("lastOpenFilter")).toString() == tiff_row);
}

// A failed open names the file above the reason, so a multi-file import that
// trips on one file says which (GitHub issue 112).
void ui_open_failed_box_names_the_file() {
  ensure_artifact_dir();
  const auto path = QFileInfo(QStringLiteral("test-artifacts/not-really-an-image.png")).absoluteFilePath();
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("this is not a PNG");
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  QString box_text;
  bool answered = false;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, [&] {
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("openFailedMessageBox")));
    if (box == nullptr || !box->isVisible()) {
      return;
    }
    poll.stop();
    box_text = box->text();
    answered = true;
    box->reject();
  });
  poll.start();
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  process_events_until([&] { return answered; }, 10000);
  poll.stop();
  CHECK(answered);
  // The full path, not just the name: a batch open of many files needs to say which one
  // failed and where it lives (GitHub issues 112 and 117).
  CHECK(box_text.startsWith(QDir::toNativeSeparators(path)));
  CHECK(box_text.contains(QStringLiteral("not-really-an-image.png")));
  CHECK(box_text.size() > QDir::toNativeSeparators(path).size() + 2);
}

// The web build keeps the commands a browser tab cannot run in its menus and answers each
// with the "get the desktop version" prompt (docs/wasm.md, "Desktop-only commands"). The
// list and the prompt are compiled on every platform, so this applies the web build's list
// to a desktop window and runs every command in it: the prompt names the command by its
// place in the menus, the command's own handler does not run, and the download button
// opens the README's download section.
// The web build's leave prompt asks while any open document shows its "*": an edit sets
// it, undo back to the saved state and a save clear it, and a modified document in a
// background tab still counts (docs/wasm.md, "Leave prompt").
void ui_web_leave_prompt_tracks_unsaved_documents() {
  using Access = patchy::ui::MainWindowTestAccess;
  auto&& [window, canvas] = ShownWindowFixture{};
  CHECK(Access::session_count(window) == 1);
  CHECK(!Access::has_unsaved_documents(window));

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(Access::has_unsaved_documents(window));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(!Access::has_unsaved_documents(window));
  require_action_by_text(window, QStringLiteral("Redo"))->trigger();
  QApplication::processEvents();
  CHECK(Access::has_unsaved_documents(window));
  Access::mark_active_session_saved(window);
  CHECK(!Access::has_unsaved_documents(window));

  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QStringLiteral("Second"));
  QApplication::processEvents();
  CHECK(Access::session_count(window) == 2);
  CHECK(!Access::has_unsaved_documents(window));
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(Access::has_unsaved_documents(window));
  Access::activate_session(window, 0);
  QApplication::processEvents();
  CHECK(!Access::active_session_is_modified(window));
  CHECK(Access::has_unsaved_documents(window));
  Access::activate_session(window, 1);
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(!Access::has_unsaved_documents(window));
  (void)canvas;
}

void ui_web_desktop_only_commands_offer_the_desktop_version() {
  auto&& [window, canvas] = ShownWindowFixture{};
  std::vector<QUrl> opened;
  patchy::ui::set_desktop_download_opener_for_testing([&opened](const QUrl& url) { opened.push_back(url); });
  const auto restore_opener = qScopeGuard([] { patchy::ui::set_desktop_download_opener_for_testing({}); });
  const auto visible_top_levels = [] {
    QSet<QWidget*> widgets;
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->isVisible()) {
        widgets.insert(widget);
      }
    }
    return widgets;
  };
  const auto top_levels_before = visible_top_levels();
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);

  patchy::ui::apply_web_desktop_only_commands(window);
  // A second pass must not stack a second prompt on a command.
  patchy::ui::apply_web_desktop_only_commands(window);

  int prompts = 0;
  for (const auto& command : patchy::ui::web_desktop_only_commands()) {
    const auto name = QString::fromLatin1(command.action_name);
    auto* action = window.findChild<QAction*>(name);
    if (action == nullptr) {
      // Rows only the web build makes: GEGL Filters stands in for the desktop submenu, and
      // a desktop build without the G'MIC engine has no library row.
      const bool web_only_row =
          name == QStringLiteral("filterGeglFiltersAction") || name == QStringLiteral("filterGmicLibraryAction");
      if (!web_only_row) {
        std::cerr << "desktop-only command names no action: " << name.toStdString() << '\n';
      }
      CHECK(web_only_row);
      continue;
    }
    CHECK(action->property(patchy::ui::kDesktopOnlyCommandProperty).toBool());
    if (!action->isVisible() || !action->isEnabled()) {
      std::cerr << "desktop-only command is hidden or disabled: " << name.toStdString() << '\n';
      CHECK(false);
      continue;
    }
    const bool own_message = command.message != nullptr;
    const auto box_name = command.box_name != nullptr ? QString::fromLatin1(command.box_name)
                                                      : QStringLiteral("desktopOnlyFeatureMessageBox");
    const bool take_download = prompts == 0;
    QString text;
    int boxes = 0;
    when_dialog_visible(box_name, [&](QDialog& dialog) {
      ++boxes;
      auto* box = qobject_cast<QMessageBox*>(&dialog);
      auto* download = dialog.findChild<QPushButton*>(QStringLiteral("desktopDownloadButton"));
      CHECK(box != nullptr && download != nullptr);
      if (box == nullptr || download == nullptr) {
        dialog.reject();
        return;
      }
      text = box->text();
      CHECK(box->textFormat() == Qt::PlainText);
      CHECK(download->text() == QStringLiteral("Get the Desktop Version"));
      CHECK(box->defaultButton() == download);
      CHECK(box->button(QMessageBox::Ok) != nullptr);
      if (name == QStringLiteral("fileImportFilesAsLayersAction")) {
        save_widget_artifact("desktop_only_prompt", dialog);
      }
      if (take_download) {
        download->click();
      } else {
        dialog.reject();
      }
    });
    action->trigger();
    QApplication::processEvents();
    CHECK(boxes == 1);
    prompts += boxes;
    if (own_message) {
      CHECK(text == QCoreApplication::translate("patchy::ui::MainWindow", command.message));
    } else {
      const auto path = patchy::ui::action_menu_path(action, &window);
      CHECK(!path.isEmpty());
      if (!text.startsWith(path + QStringLiteral(" does not work in the web version of Patchy."))) {
        std::cerr << "unexpected desktop-only prompt for " << name.toStdString() << ": " << text.toStdString() << '\n';
        CHECK(false);
      }
    }
    // Nothing the command used to do happened: no dialog, float window or document.
    if (visible_top_levels() != top_levels_before) {
      std::cerr << "desktop-only command still ran its handler: " << name.toStdString() << '\n';
      CHECK(false);
      for (auto* widget : visible_top_levels() - top_levels_before) {
        widget->close();
      }
    }
    CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before);
  }
  // Everything this platform builds was run; only the first answer took the download.
  CHECK(prompts >= static_cast<int>(patchy::ui::web_desktop_only_commands().size()) - 2);
  CHECK(opened.size() == 1U);
  CHECK(!opened.empty() && opened.front() == QUrl(QStringLiteral("https://github.com/SethRobinson/Patchy#download")));

  // The prompt names a command by its menus, without mnemonics or the ellipsis.
  const auto check_path = [&window](const char* action_name, const QString& expected) {
    const auto path = patchy::ui::action_menu_path(require_action(window, action_name), &window);
    if (path != expected) {
      std::cerr << "menu path of " << action_name << ": " << path.toStdString() << '\n';
    }
    CHECK(path == expected);
  };
  check_path("filePrintAction", QStringLiteral("File › Print"));
  check_path("fileExportDocumentsToFolderAction", QStringLiteral("File › Export › Documents to Folder"));
  check_path("pluginsOpenAiImagesAction",
             QStringLiteral("Plugins › Companions › OpenAI Image Tools via API Key (built-in)"));
  check_path("pluginsGeminiImagesAction",
             QStringLiteral("Plugins › Companions › Gemini Image Tools via API Key (built-in)"));
  // A command in no menu of the window (the document tab menu's Float in Window) is named alone.
  QAction loose(QStringLiteral("&Loose Command..."));
  CHECK(patchy::ui::action_menu_path(&loose, &window) == QStringLiteral("Loose Command"));
  CHECK(patchy::ui::action_menu_path(&loose, nullptr) == QStringLiteral("Loose Command"));
  CHECK(patchy::ui::action_menu_path(nullptr, &window).isEmpty());
}

// A file whose name says another format, or none, opens by its content (GitHub issue
// 362): a PSD named src.bin, a PNG named .jpg, a JPEG named .png, a PSD with no extension.
// Save on such a document goes to Save As with the real extension suggested, and never
// writes over the mislabeled file. Bytes Patchy cannot read still fail with a message.
void ui_open_by_content_when_the_extension_is_wrong() {
  ensure_artifact_dir();
  const auto dir = patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"open-by-content")));
  const auto stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  const auto psd_path = QDir(dir).filePath(QStringLiteral("real.psd"));
  const auto bin_path = QDir(dir).filePath(stem + QStringLiteral(" src.bin"));
  const auto bare_path = QDir(dir).filePath(QStringLiteral("src"));
  const auto png_as_jpg = QDir(dir).filePath(QStringLiteral("photo.jpg"));
  const auto jpg_as_png = QDir(dir).filePath(QStringLiteral("picture.png"));
  const auto noise_path = QDir(dir).filePath(QStringLiteral("noise.bin"));
  {
    patchy::ui::MainWindow writer;
    patchy::ui::MainWindowTestAccess::create_document(writer, 32, 24);
    CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(writer, psd_path));
  }
  CHECK(QFile::copy(psd_path, bin_path));
  CHECK(QFile::copy(psd_path, bare_path));
  QImage image(8, 6, QImage::Format_RGB32);
  image.fill(QColor(200, 40, 40));
  CHECK(image.save(png_as_jpg, "PNG"));
  CHECK(image.save(jpg_as_png, "JPG"));
  {
    QFile noise(noise_path);
    CHECK(noise.open(QIODevice::WriteOnly));
    noise.write(QByteArray("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x00\xfe\xfd", 12));
  }
  QByteArray psd_bytes;
  {
    QFile file(psd_path);
    CHECK(file.open(QIODevice::ReadOnly));
    psd_bytes = file.readAll();
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  const auto before = patchy::ui::MainWindowTestAccess::session_count(window);

  // Drag and drop accepts the mislabeled file (the drag check sniffs unknown extensions).
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(bin_path)});
    QDragEnterEvent enter(drag_event_position(QPoint(50, 50)), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    CHECK(patchy::ui::MainWindowTestAccess::accept_open_file_drag(window, &enter));
  }

  // A file opened by content: its size, the status note, and Save's suggested name.
  const auto save_suggests = [&](const QString& expected_name) {
    QString suggested;
    bool answered = false;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, [&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
      if (dialog == nullptr || !dialog->isVisible()) {
        return;
      }
      poll.stop();
      const auto selected = dialog->selectedFiles();
      suggested = selected.isEmpty() ? QString() : QFileInfo(selected.first()).fileName();
      answered = true;
      dialog->reject();
    });
    poll.start();
    CHECK(!patchy::ui::MainWindowTestAccess::save_document(window));
    poll.stop();
    CHECK(answered);
    CHECK(suggested == expected_name);
  };

  patchy::ui::MainWindowTestAccess::open_document_path(window, bin_path);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 1U);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_path(window) == bin_path);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).width() == 32);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Photoshop")));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral(".psd")));
  save_suggests(stem + QStringLiteral(" src.psd"));
  {
    QFile file(bin_path);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == psd_bytes);  // Save never wrote under the misleading name
  }

  patchy::ui::MainWindowTestAccess::open_document_path(window, bare_path);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 2U);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).height() == 24);
  save_suggests(QStringLiteral("src.psd"));

  patchy::ui::MainWindowTestAccess::open_document_path(window, png_as_jpg);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 3U);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).width() == 8);
  save_suggests(QStringLiteral("photo.png"));

  patchy::ui::MainWindowTestAccess::open_document_path(window, jpg_as_png);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 4U);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).height() == 6);
  save_suggests(QStringLiteral("picture.jpg"));

  // Save As to a name that fits gives the document its own file: Save writes in place again.
  {
    patchy::ui::MainWindowTestAccess::activate_session(window, before);
    const auto psd_fixed = QDir(dir).filePath(stem + QStringLiteral(" src.psd"));
    CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_fixed));
    CHECK(patchy::ui::MainWindowTestAccess::active_session_path(window) == psd_fixed);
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
    CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
    poll.stop();
    CHECK(!dialog_seen);
  }

  // Bytes Patchy cannot read still fail, naming the file.
  QString box_text;
  bool answered = false;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, [&] {
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("openFailedMessageBox")));
    if (box == nullptr || !box->isVisible()) {
      return;
    }
    poll.stop();
    box_text = box->text();
    answered = true;
    box->reject();
  });
  poll.start();
  patchy::ui::MainWindowTestAccess::open_document_path(window, noise_path);
  process_events_until([&] { return answered; }, 10000);
  poll.stop();
  CHECK(answered);
  CHECK(box_text.contains(QStringLiteral("noise.bin")));
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 4U);
}

// Paint.NET documents (GitHub issue 379) open through load_document_from_path with their
// layers, by content under a wrong or missing extension, offer Paint.NET's blend modes in
// the Layers panel only, and a PSD save of one says those modes became Normal.
void ui_pdn_files_open_with_layers_and_by_content() {
  ensure_artifact_dir();
  const auto dir = patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"pdn-open")));
  namespace build = patchy::test::pdn_build;
  build::PdnSpec spec;
  spec.width = 6;
  spec.height = 4;
  build::LayerSpec background;
  background.name = "Background";
  background.is_background = true;
  background.bgra = build::bgra_surface(6, 4, [](std::int32_t x, std::int32_t y) -> std::array<std::uint8_t, 4> {
    return {static_cast<std::uint8_t>(x * 40), static_cast<std::uint8_t>(y * 60), 90, 255};
  });
  build::LayerSpec xor_layer;
  xor_layer.name = "Xor layer";
  xor_layer.blend = 13;
  xor_layer.blend_op = "Xor";
  xor_layer.opacity = 200;
  xor_layer.bgra = build::bgra_surface(6, 4, [](std::int32_t, std::int32_t) -> std::array<std::uint8_t, 4> {
    return {255, 128, 0, 255};
  });
  spec.layers = {background, xor_layer};
  const auto bytes = build::build_pdn(spec);
  const auto write = [&](const QString& name) {
    const auto path = QDir(dir).filePath(name);
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    return path;
  };
  const auto stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  const auto pdn_path = write(stem + QStringLiteral(".pdn"));
  const auto bin_path = write(QStringLiteral("drawing.bin"));
  const auto png_path = write(QStringLiteral("drawing.png"));

  auto&& [window, canvas] = ShownWindowFixture{};
  const auto before = patchy::ui::MainWindowTestAccess::session_count(window);
  const auto check_document = [&] {
    const auto& document = patchy::ui::MainWindowTestAccess::document(window);
    CHECK(document.width() == 6 && document.height() == 4);
    CHECK(document.layers().size() == 2);
    CHECK(document.layers()[0].name() == "Background");
    CHECK(patchy::background_layer(document.layers(), 6, 4) != nullptr);
    CHECK(document.layers()[1].name() == "Xor layer");
    CHECK(document.layers()[1].blend_mode() == patchy::BlendMode::Xor);
    CHECK(std::abs(document.layers()[1].opacity() - 200.0F / 255.0F) < 0.001F);
  };
  patchy::ui::MainWindowTestAccess::open_document_path(window, pdn_path);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 1U);
  check_document();
  // The Layers panel shows the active layer's Paint.NET mode by name.
  auto* blend_combo = window.findChild<QComboBox*>(QStringLiteral("layerBlendModeCombo"));
  CHECK(blend_combo != nullptr && blend_combo->currentText() == QStringLiteral("Xor"));

  // An unknown extension opens by content; a .png name fails as PNG, then opens by content.
  patchy::ui::MainWindowTestAccess::open_document_path(window, bin_path);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 2U);
  check_document();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Paint.NET")));
  patchy::ui::MainWindowTestAccess::open_document_path(window, png_path);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == before + 3U);
  check_document();

  // No menu lists Paint.NET's modes; the Layers panel shows one only while a selected
  // layer uses it, so nobody picks a mode a PSD cannot keep.
  const std::array paint_dot_net_modes{patchy::BlendMode::Reflect, patchy::BlendMode::Glow, patchy::BlendMode::Negation,
                                       patchy::BlendMode::Xor};
  for (const auto menu : {patchy::ui::BlendModeMenu::Layer, patchy::ui::BlendModeMenu::Folder,
                          patchy::ui::BlendModeMenu::Effect, patchy::ui::BlendModeMenu::Filter}) {
    QComboBox combo;
    patchy::ui::add_blend_mode_items(&combo, menu);
    for (const auto mode : paint_dot_net_modes) {
      CHECK(combo.findData(static_cast<int>(mode)) < 0);
    }
  }
  CHECK(blend_combo->findData(static_cast<int>(patchy::BlendMode::Xor)) == blend_combo->count() - 1);
  CHECK(blend_combo->findData(static_cast<int>(patchy::BlendMode::Negation)) < 0);
  {
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    const auto background_id = document.layers()[0].id();
    const auto xor_id = document.layers()[1].id();
    // A normal layer: no Paint.NET row.
    patchy::ui::MainWindowTestAccess::select_layers(window, {background_id}, background_id);
    QApplication::processEvents();
    CHECK(blend_combo->findData(static_cast<int>(patchy::BlendMode::Xor)) < 0);
    // Both selected, the Normal one active: the Xor row shows for the other.
    patchy::ui::MainWindowTestAccess::select_layers(window, {background_id, xor_id}, background_id);
    QApplication::processEvents();
    CHECK(blend_combo->findData(static_cast<int>(patchy::BlendMode::Xor)) >= 0);
    CHECK(blend_combo->currentText() == QStringLiteral("Normal"));
    // Switching the Xor layer to Normal removes the row; undo brings it back.
    patchy::ui::MainWindowTestAccess::select_layers(window, {xor_id}, xor_id);
    QApplication::processEvents();
    CHECK(blend_combo->currentText() == QStringLiteral("Xor"));
    blend_combo->setCurrentIndex(blend_combo->findData(static_cast<int>(patchy::BlendMode::Normal)));
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::document(window).find_layer(xor_id)->blend_mode() ==
          patchy::BlendMode::Normal);
    CHECK(blend_combo->findData(static_cast<int>(patchy::BlendMode::Xor)) < 0);
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::document(window).find_layer(xor_id)->blend_mode() ==
          patchy::BlendMode::Xor);
    CHECK(blend_combo->currentText() == QStringLiteral("Xor"));
  }

  // A PSD save asks (docs/blend-modes.md, "Layered saves"); Save as Normal writes them as
  // Normal and says so.
  const auto psd_path = QDir(dir).filePath(QStringLiteral("saved.psd"));
  bool asked = false;
  QTimer::singleShot(0, [&asked] {
    if (auto* box = qobject_cast<QMessageBox*>(
            patchy::test::ui::find_top_level_dialog(QStringLiteral("unsupportedBlendModesMessageBox")))) {
      if (auto* normal = box->findChild<QAbstractButton*>(QStringLiteral("unsupportedBlendModesNormalButton"))) {
        asked = true;
        normal->click();
      }
    }
  });
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  CHECK(asked);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("saved as Normal")));
  QFile saved(psd_path);
  CHECK(saved.open(QIODevice::ReadOnly));
  const auto saved_bytes = saved.readAll();
  const auto reread = patchy::psd::DocumentIo::read(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(saved_bytes.constData()), static_cast<std::size_t>(saved_bytes.size())));
  CHECK(reread.layers().size() == 2 && reread.layers()[1].blend_mode() == patchy::BlendMode::Normal);

  // The Paint.NET 5 demo file, for the visual record: layers, names and modes in the panel.
  patchy::ui::MainWindowTestAccess::open_document_path(
      window, patchy::ui::to_qstring(patchy::test::committed_format_fixture_path("pdn", "demo.pdn")));
  CHECK(patchy::ui::MainWindowTestAccess::document(window).layers().size() == 6);
  QApplication::processEvents();
  save_widget_artifact("ui_pdn_demo_opened", window);
}

void ui_open_recent_folders_list_two_hundred_folders_with_filter() {
  ensure_artifact_dir();
  QStringList recent_folders;
  for (int i = 0; i < 205; ++i) {
    const auto folder =
        QFileInfo(QStringLiteral("test-artifacts/recent-folder-%1").arg(i, 3, 10, QLatin1Char('0')))
            .absoluteFilePath();
    CHECK(QDir().mkpath(folder));
    recent_folders << folder;
  }

  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFolders"), recent_folders);
    settings.sync();
  }

  auto&& [window, canvas] = ShownWindowFixture{};

  // Open Recent Folder matches Open Recent File: a filter row over one scrolling list
  // of every entry (the persisted cap is 200), no paged submenus or per-folder rows.
  auto* folders_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentFolderMenu"));
  CHECK(folders_menu != nullptr);
  CHECK(folders_menu->actions().size() >= 2);
  CHECK(folders_menu->actions()[0]->objectName() == QStringLiteral("fileOpenRecentFolderFilterAction"));
  CHECK(folders_menu->actions()[1]->objectName() == QStringLiteral("fileOpenRecentFolderListAction"));
  auto* filter_edit = folders_menu->findChild<QLineEdit*>(QStringLiteral("fileOpenRecentFolderFilterEdit"));
  CHECK(filter_edit != nullptr);
  CHECK(filter_edit->placeholderText() == QStringLiteral("Filter recent folders..."));
  auto* list = folders_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentFolderList"));
  CHECK(list != nullptr);
  const auto all_paths = recent_menu_paths(*folders_menu);
  CHECK(all_paths.size() == 200);
  for (int i = 0; i < all_paths.size(); ++i) {
    CHECK(all_paths[i] == recent_folders[i]);
  }
  CHECK(!all_paths.contains(recent_folders[200]));
  for (auto* action : folders_menu->actions()) {
    CHECK(action->menu() == nullptr);
    CHECK(action->data().toString().isEmpty());
  }
  CHECK(folders_menu->actions().contains(require_action(window, "fileClearRecentFoldersAction")));
  // Two-line rows: the folder's name over its parent directory.
  auto* first_row = recent_menu_list_item(*folders_menu, recent_folders[0]);
  CHECK(first_row != nullptr);
  CHECK(first_row->text() == QStringLiteral("recent-folder-000"));
  CHECK(first_row->toolTip() == QDir::toNativeSeparators(recent_folders[0]));

  folders_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  CHECK(list->isVisible());
  CHECK(list->verticalScrollBar()->maximum() > 0);
  CHECK(list->height() <= 12 * 40 + 14);
  CHECK(folders_menu->width() <= 640);
  if (auto* screen = QApplication::primaryScreen(); screen != nullptr) {
    CHECK(folders_menu->height() <= screen->availableGeometry().height());
  }
  save_widget_artifact("ui_open_recent_folder_scrolling_list", *folders_menu);
  const auto list_height = list->height();

  // The filter narrows the whole list without resizing it; arrows move the highlight.
  filter_edit->setText(QStringLiteral("folder-05"));
  QApplication::processEvents();
  const auto filtered = recent_menu_paths(*folders_menu);
  CHECK(filtered.size() == 10);
  CHECK(filtered.front() == recent_folders[50]);
  CHECK(filtered.back() == recent_folders[59]);
  CHECK(list->height() == list_height);
  CHECK(list->currentRow() == 0);
  send_key(*filter_edit, Qt::Key_Down);
  CHECK(list->currentItem()->data(patchy::ui::kRecentPathRole).toString() == recent_folders[51]);

  filter_edit->setText(QStringLiteral("zzz-no-such-folder"));
  QApplication::processEvents();
  CHECK(recent_menu_paths(*folders_menu).isEmpty());
  CHECK(list->count() == 1);
  CHECK(list->item(0)->text() == QStringLiteral("No matching recent folders"));

  // Right-click on a row offers Copy Folder Path.
  filter_edit->setText(QStringLiteral("folder-05"));
  QApplication::processEvents();
  QApplication::clipboard()->clear();
  auto* row = recent_menu_list_item(*folders_menu, recent_folders[50]);
  CHECK(row != nullptr);
  bool saw_context_menu = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* copy_action = find_menu_action_by_text(*menu, QStringLiteral("Copy Folder Path"));
      CHECK(copy_action != nullptr);
      CHECK(copy_action->objectName() == QStringLiteral("recentFolderCopyPathAction"));
      copy_action->trigger();
      menu->close();
      saw_context_menu = true;
      return;
    }
    CHECK(false);
  }));
  const auto context_point = list->visualItemRect(row).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(list->viewport(), &context_event);
  QApplication::processEvents();
  CHECK(saw_context_menu);
  CHECK(QApplication::clipboard()->text() == QDir::toNativeSeparators(recent_folders[50]));

  // Enter opens the Open dialog in the highlighted folder, after the menu closes.
  folders_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  filter_edit = folders_menu->findChild<QLineEdit*>(QStringLiteral("fileOpenRecentFolderFilterEdit"));
  CHECK(filter_edit != nullptr);
  filter_edit->setText(QStringLiteral("folder-05"));
  QApplication::processEvents();
  send_key(*filter_edit, Qt::Key_Down);
  const auto opened_in = answer_deferred_open_dialog([&] {
    send_key(*filter_edit, Qt::Key_Return);
    CHECK(!folders_menu->isVisible());
  });
  CHECK(opened_in == QFileInfo(recent_folders[51]).absoluteFilePath());
}

void ui_recent_file_context_menu_copies_path() {
  ensure_artifact_dir();
  const auto first_path = QFileInfo(QStringLiteral("test-artifacts/recent-copy-target.psd")).absoluteFilePath();
  {
    QFile first(first_path);
    CHECK(first.open(QIODevice::WriteOnly));
    CHECK(first.write("patchy psd placeholder") > 0);
  }

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{first_path});
    settings.sync();
  }

  QApplication::clipboard()->clear();

  auto&& [window, canvas] = ShownWindowFixture{};

  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(recent_menu != nullptr);
  CHECK(recent_menu->contextMenuPolicy() == Qt::CustomContextMenu);
  CHECK(!recent_menu->actions().isEmpty());
  // The file entry is a row of the menu's scrolling list.
  auto* recent_list = recent_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentList"));
  CHECK(recent_list != nullptr);
  auto* recent_row = recent_menu_list_item(*recent_menu, first_path);
  CHECK(recent_row != nullptr);

  recent_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();

  bool saw_context_menu = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* copy_action = find_menu_action_by_text(*menu, QStringLiteral("Copy File Path"));
      CHECK(copy_action != nullptr);
      CHECK(copy_action->objectName() == QStringLiteral("recentFileCopyPathAction"));
      auto* explorer_action = find_menu_action_by_text(*menu, QStringLiteral("Open in File Explorer"));
      CHECK(explorer_action != nullptr);
      CHECK(explorer_action->objectName() == QStringLiteral("recentFileOpenInExplorerAction"));
      copy_action->trigger();
      menu->close();
      saw_context_menu = true;
      return;
    }
    CHECK(false);
  }));

  const auto context_point = recent_list->visualItemRect(recent_row).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  recent_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(recent_list->viewport(), &context_event);
  QApplication::processEvents();

  CHECK(saw_context_menu);
  CHECK(QApplication::clipboard()->text() == QDir::toNativeSeparators(first_path));
  recent_menu->close();
}

void ui_recent_folder_context_menu_copies_path_and_offers_explorer() {
  ensure_artifact_dir();
  const auto folder = QFileInfo(QStringLiteral("test-artifacts/recent-folder-context")).absoluteFilePath();
  CHECK(QDir().mkpath(folder));

  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFolders"), QStringList{folder});
    settings.sync();
  }

  QApplication::clipboard()->clear();

  auto&& [window, canvas] = ShownWindowFixture{};

  auto* folders_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentFolderMenu"));
  CHECK(folders_menu != nullptr);
  CHECK(folders_menu->contextMenuPolicy() == Qt::CustomContextMenu);
  CHECK(!folders_menu->actions().isEmpty());
  auto* folder_list = folders_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentFolderList"));
  CHECK(folder_list != nullptr);
  auto* folder_row = recent_menu_list_item(*folders_menu, folder);
  CHECK(folder_row != nullptr);

  folders_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();

  bool saw_context_menu = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("recentFileContextMenu")) {
        continue;
      }
      auto* copy_action = find_menu_action_by_text(*menu, QStringLiteral("Copy Folder Path"));
      CHECK(copy_action != nullptr);
      CHECK(copy_action->objectName() == QStringLiteral("recentFolderCopyPathAction"));
      // Confirm the Explorer option is present, but do not trigger it (it would spawn explorer.exe).
      auto* explorer_action = find_menu_action_by_text(*menu, QStringLiteral("Open in File Explorer"));
      CHECK(explorer_action != nullptr);
      CHECK(explorer_action->objectName() == QStringLiteral("recentFolderOpenInExplorerAction"));
      copy_action->trigger();
      menu->close();
      saw_context_menu = true;
      return;
    }
    CHECK(false);
  }));

  const auto context_point = folder_list->visualItemRect(folder_row).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  folder_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(folder_list->viewport(), &context_event);
  QApplication::processEvents();

  CHECK(saw_context_menu);
  CHECK(QApplication::clipboard()->text() == QDir::toNativeSeparators(folder));
  folders_menu->close();
}

void ui_save_as_remembers_last_save_directory_between_windows() {
  ensure_artifact_dir();
  const auto remembered_dir = QFileInfo(QStringLiteral("test-artifacts/remembered-save-dir")).absoluteFilePath();
  CHECK(QDir().mkpath(remembered_dir));
  const auto saved_path = QDir(remembered_dir).filePath(QStringLiteral("remembered-save.psd"));
  QFile::remove(saved_path);

  SettingsValueRestorer last_save_directory_restorer(QStringLiteral("lastSaveDirectory"));
  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));

  {
    auto&& [window, canvas] = ShownWindowFixture{};
    bool saved = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
      CHECK(dialog != nullptr);
      dialog->setDirectory(remembered_dir);
      dialog->selectFile(saved_path);
      saved = true;
      static_cast<QDialog*>(dialog)->accept();
    }));
    require_action(window, "fileSaveAsAction")->trigger();
    CHECK(saved);
    CHECK(QFileInfo::exists(saved_path));
  }

  {
    auto settings = patchy::ui::app_settings();
    CHECK(QFileInfo(settings.value(QStringLiteral("lastSaveDirectory")).toString()).absoluteFilePath() ==
          QFileInfo(remembered_dir).absoluteFilePath());
  }

  auto&& [next_window, canvas] = ShownWindowFixture{};

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    CHECK(QFileInfo(dialog->directory().absolutePath()).absoluteFilePath() ==
          QFileInfo(remembered_dir).absoluteFilePath());
    const auto selected_files = dialog->selectedFiles();
    CHECK(!selected_files.isEmpty());
    CHECK(QFileInfo(selected_files.first()).absolutePath() == QFileInfo(remembered_dir).absoluteFilePath());
    saw_dialog = true;
    dialog->reject();
  }));
  require_action(next_window, "fileSaveAsAction")->trigger();
  CHECK(saw_dialog);
}

void ui_open_remembers_last_directory_and_lists_recent_folders() {
  ensure_artifact_dir();
  const auto folder_a = QFileInfo(QStringLiteral("test-artifacts/recent-open-dir-a")).absoluteFilePath();
  const auto folder_b = QFileInfo(QStringLiteral("test-artifacts/recent-open-dir-b")).absoluteFilePath();
  const auto missing_folder = QFileInfo(QStringLiteral("test-artifacts/recent-open-dir-missing")).absoluteFilePath();
  CHECK(QDir().mkpath(folder_a));
  CHECK(QDir().mkpath(folder_b));
  remove_test_scratch_dir(missing_folder);

  SettingsValueRestorer last_open_directory_restorer(QStringLiteral("lastOpenDirectory"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("lastOpenDirectory"), folder_a);
    // Include a stale entry to confirm self-healing drops folders that no longer exist.
    settings.setValue(QStringLiteral("recentFolders"), QStringList{folder_a, missing_folder, folder_b});
    settings.sync();
  }

  auto&& [window, canvas] = ShownWindowFixture{};

  auto* folders_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentFolderMenu"));
  CHECK(folders_menu != nullptr);
  const auto listed_folders = [folders_menu] { return recent_menu_paths(*folders_menu); };
  // The stale entry drops once the background existence check reports back.
  CHECK(process_events_until([&] { return listed_folders() == QStringList({folder_a, folder_b}); }));
  CHECK(folders_menu->actions().contains(require_action(window, "fileClearRecentFoldersAction")));

  // The Open dialog starts in the remembered directory.
  bool saw_open_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    CHECK(dialog != nullptr);
    CHECK(QFileInfo(dialog->directory().absolutePath()).absoluteFilePath() ==
          QFileInfo(folder_a).absoluteFilePath());
    saw_open_dialog = true;
    dialog->reject();
  }));
  require_action(window, "fileOpenAction")->trigger();
  CHECK(saw_open_dialog);

  // Picking a recent folder opens the dialog pointed at that folder.
  auto* folder_list = folders_menu->findChild<QListWidget*>(QStringLiteral("fileOpenRecentFolderList"));
  CHECK(folder_list != nullptr);
  auto* folder_b_row = recent_menu_list_item(*folders_menu, folder_b);
  CHECK(folder_b_row != nullptr);
  const auto opened_in = answer_deferred_open_dialog([&] { emit folder_list->itemClicked(folder_b_row); });
  CHECK(opened_in == QFileInfo(folder_b).absoluteFilePath());

  // Clearing empties both the menu and the persisted list.
  require_action(window, "fileClearRecentFoldersAction")->trigger();
  QApplication::processEvents();
  CHECK(recent_menu_paths(*folders_menu).isEmpty());
  CHECK(!folders_menu->isEnabled());
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("recentFolders")).toStringList().isEmpty());
  }
}

// Recent-history existence checks run on a worker and skip network paths: an
// unreachable share used to block startup and every File menu open for the SMB
// timeout. The unroutable TEST-NET host would hold a stat far past the wait
// below, so the missing local entry dropping in time proves the share was not
// stat'ed, and the share entry stays listed.
// The mount classifier behind is_network_recent_path on macOS and Linux: a
// synthetic table, so the result does not depend on the machine's mounts.
void ui_network_mount_classification_uses_deepest_mount_point() {
  using patchy::ui::MountEntry;
  const std::vector<MountEntry> mounts{
      {QStringLiteral("/"), QStringLiteral("apfs"), true},
      {QStringLiteral("/Volumes/share"), QStringLiteral("smbfs"), false},
      {QStringLiteral("/Volumes/share2"), QStringLiteral("apfs"), true},
      {QStringLiteral("/Volumes/share/nested-local"), QStringLiteral("apfs"), true},
      {QStringLiteral("/mnt/nas/"), QStringLiteral("nfs4"), true},  // Linux: the type decides
      {QStringLiteral("/run/user/1000/gvfs"), QStringLiteral("fuse.gvfsd-fuse"), true},
      {QStringLiteral("/net"), QStringLiteral("autofs"), true},
      {QStringLiteral("/media/usb"), QStringLiteral("fuse.ntfs-3g"), true},
  };
  const auto network = [&](const char* path) {
    return patchy::ui::path_is_on_network_mount(QString::fromUtf8(path), mounts);
  };
  CHECK(!network("/Users/someone/Pictures/a.psd"));
  CHECK(network("/Volumes/share/a.psd"));
  CHECK(network("/Volumes/share"));
  CHECK(!network("/Volumes/share2/a.psd"));   // sibling with a common prefix
  CHECK(!network("/Volumes/sharex/a.psd"));   // no component boundary match
  CHECK(!network("/Volumes/share/nested-local/a.psd"));  // deeper local mount wins
  CHECK(network("/mnt/nas/photos/a.psd"));    // trailing slash on the mount point
  CHECK(network("/run/user/1000/gvfs/smb-share:server=nas/a.psd"));
  CHECK(network("/net/box/a.psd"));           // automount trigger
  CHECK(!network("/media/usb/a.psd"));        // local FUSE stays local
  CHECK(!network(""));
  CHECK(!patchy::ui::path_is_on_network_mount(QStringLiteral("/anything"), {}));

  const auto* entry = patchy::ui::mount_for_path(QStringLiteral("/Volumes/share/x/y"), mounts);
  CHECK(entry != nullptr && entry->file_system == QStringLiteral("smbfs"));
  CHECK(patchy::ui::is_network_file_system_type(QStringLiteral("cifs")));
  CHECK(patchy::ui::is_network_file_system_type(QStringLiteral("fuse.sshfs")));
  CHECK(!patchy::ui::is_network_file_system_type(QStringLiteral("ext4")));
  CHECK(!patchy::ui::is_network_file_system_type(QStringLiteral("fuse.portal")));

  // /proc/self/mounts escapes spaces in mount points as \040.
  const auto parsed = patchy::ui::parse_proc_mounts(
      "proc /proc proc rw,nosuid 0 0\n"
      "/dev/sda1 / ext4 rw,relatime 0 0\n"
      "nas:/export /mnt/my\\040nas nfs4 rw,vers=4.2 0 0\n"
      "gvfsd-fuse /run/user/1000/gvfs fuse.gvfsd-fuse rw,nosuid,nodev,user_id=1000 0 0\n"
      "broken line\n");
  CHECK(parsed.size() == 4);
  if (parsed.size() == 4) {
    CHECK(parsed[1].mount_point == QStringLiteral("/"));
    CHECK(parsed[1].local);
    CHECK(parsed[2].mount_point == QStringLiteral("/mnt/my nas"));
    CHECK(parsed[2].file_system == QStringLiteral("nfs4"));
    CHECK(!parsed[2].local);
    CHECK(!parsed[3].local);
  }
  CHECK(patchy::ui::path_is_on_network_mount(QStringLiteral("/mnt/my nas/a.psd"), parsed));
  CHECK(!patchy::ui::path_is_on_network_mount(QStringLiteral("/home/x/a.psd"), parsed));

  // The live table never blocks and, off Windows, always knows the root.
  const auto live = patchy::ui::read_system_mounts();
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
  CHECK(!live.empty());
  CHECK(patchy::ui::mount_for_path(QStringLiteral("/"), live) != nullptr);
#else
  CHECK(live.empty());
#endif
}

}  // namespace

std::vector<patchy::test::TestCase> app_shell_tests_part1() {
  return {
      {"ui_derived_font_sizes_scale_in_points_and_pixels", ui_derived_font_sizes_scale_in_points_and_pixels},
      {"ui_startup_opens_empty_workspace_with_start_panel", ui_startup_opens_empty_workspace_with_start_panel},
      {"ui_start_panel_recent_files_open_on_click", ui_start_panel_recent_files_open_on_click},
      {"ui_start_panel_clipboard_button_follows_open_from_clipboard",
       ui_start_panel_clipboard_button_follows_open_from_clipboard},
      {"ui_large_document_session_keeps_loading_responsive", ui_large_document_session_keeps_loading_responsive},
      {"ui_start_panel_recent_files_scroll_and_context_menu", ui_start_panel_recent_files_scroll_and_context_menu},
      {"ui_start_panel_recent_row_remove_button_and_menu", ui_start_panel_recent_row_remove_button_and_menu},
      {"ui_open_recent_menu_remove_keeps_place", ui_open_recent_menu_remove_keeps_place},
      {"ui_empty_workspace_disables_document_commands", ui_empty_workspace_disables_document_commands},
      {"ui_start_panel_recent_filter_narrows_rows_and_opens_match", ui_start_panel_recent_filter_narrows_rows_and_opens_match},
      {"ui_start_panel_recent_list_follows_open_and_close", ui_start_panel_recent_list_follows_open_and_close},
      {"ui_start_panel_background_click_frees_ctrl_v_for_path_paste", ui_start_panel_background_click_frees_ctrl_v_for_path_paste},
      {"ui_start_panel_shows_about_info_and_update_status", ui_start_panel_shows_about_info_and_update_status},
      {"ui_main_window_renders_color_controls", ui_main_window_renders_color_controls},
      {"ui_layer_panel_new_layer_menu_lists_fills_and_adjustments", ui_layer_panel_new_layer_menu_lists_fills_and_adjustments},
      {"ui_window_menu_lists_panels_and_toolbars", ui_window_menu_lists_panels_and_toolbars},
      {"ui_window_menu_keeps_open_documents_in_a_submenu", ui_window_menu_keeps_open_documents_in_a_submenu},
      {"ui_image_menu_opens_animation_preview", ui_image_menu_opens_animation_preview},
      {"ui_window_menu_hides_collapsed_panel", ui_window_menu_hides_collapsed_panel},
      {"ui_window_panel_hotkeys_show_and_hide_panels", ui_window_panel_hotkeys_show_and_hide_panels},
      {"ui_panel_close_and_reopen_keeps_full_width", ui_panel_close_and_reopen_keeps_full_width},
      {"ui_panel_collapse_and_close_leave_no_gap", ui_panel_collapse_and_close_leave_no_gap},
      {"ui_panel_all_collapsed_stack_at_top", ui_panel_all_collapsed_stack_at_top},
      {"ui_panel_column_short_window_keeps_sections_apart", ui_panel_column_short_window_keeps_sections_apart},
      {"ui_panel_title_drag_reorders_sections", ui_panel_title_drag_reorders_sections},
      {"ui_panel_tab_drag_reorders_tabs", ui_panel_tab_drag_reorders_tabs},
      {"ui_panel_drag_onto_header_merges_into_tabs", ui_panel_drag_onto_header_merges_into_tabs},
      {"ui_panel_title_click_expands_and_double_click_collapses",
       ui_panel_title_click_expands_and_double_click_collapses},
      {"ui_panel_titles_hide_for_expanded_panels", ui_panel_titles_hide_for_expanded_panels},
      {"ui_panel_titles_hidden_keep_settings_gears", ui_panel_titles_hidden_keep_settings_gears},
      {"ui_panel_titles_setting_returns_in_the_next_window", ui_panel_titles_setting_returns_in_the_next_window},
      {"ui_panel_header_right_click_opens_panel_menu", ui_panel_header_right_click_opens_panel_menu},
      {"ui_panel_list_opens_on_toolbar_right_click", ui_panel_list_opens_on_toolbar_right_click},
      {"ui_panel_layout_returns_in_the_next_window", ui_panel_layout_returns_in_the_next_window},
      {"ui_reset_panels_restores_first_launch_layout", ui_reset_panels_restores_first_launch_layout},
      {"ui_reset_panels_keeps_the_window_geometry", ui_reset_panels_keeps_the_window_geometry},
      {"ui_screen_modes_cycle_hide_chrome_and_restore_standard", ui_screen_modes_cycle_hide_chrome_and_restore_standard},
      {"ui_screen_modes_return_to_maximized", ui_screen_modes_return_to_maximized},
      {"ui_screen_modes_palette_button_and_escape_return_to_maximized",
       ui_screen_modes_palette_button_and_escape_return_to_maximized},
      {"ui_screen_modes_escape_and_context_menu_return_to_standard", ui_screen_modes_escape_and_context_menu_return_to_standard},
      {"ui_screen_modes_title_bar_double_click_returns_to_standard", ui_screen_modes_title_bar_double_click_returns_to_standard},
      {"ui_screen_mode_button_cycles_and_lists_modes", ui_screen_mode_button_cycles_and_lists_modes},
      {"ui_tool_palette_quick_mask_button_shows_its_icon", ui_tool_palette_quick_mask_button_shows_its_icon},
      {"ui_tool_palette_overflow_hides_quick_mask_before_swatches", ui_tool_palette_overflow_hides_quick_mask_before_swatches},
      {"ui_tool_palette_extension_survives_resize_cycles", ui_tool_palette_extension_survives_resize_cycles},
      {"ui_tool_palette_extension_button_expands_palette", ui_tool_palette_extension_button_expands_palette},
      {"ui_tool_palette_expansion_keeps_the_document_centered", ui_tool_palette_expansion_keeps_the_document_centered},
      {"ui_tool_palette_expansion_keeps_columns_tight_and_aligned", ui_tool_palette_expansion_keeps_columns_tight_and_aligned},
      {"ui_tool_palette_expansion_sticky_after_tool_pick", ui_tool_palette_expansion_sticky_after_tool_pick},
      {"ui_tool_palette_expanded_zoom_double_click_sets_actual_pixels", ui_tool_palette_expanded_zoom_double_click_sets_actual_pixels},
      {"ui_tool_palette_animated_collapse_realigns_buttons", ui_tool_palette_animated_collapse_realigns_buttons},
      {"ui_tool_palette_expansion_collapses_when_window_fits_again", ui_tool_palette_expansion_collapses_when_window_fits_again},
      {"ui_dissolve_clipped_render_matches_full_render", ui_dissolve_clipped_render_matches_full_render},
      {"ui_window_force_refresh_action_rebuilds_cache", ui_window_force_refresh_action_rebuilds_cache},
      {"ui_canvas_ignores_opaque_psd_flat_cache_for_first_paint_transparency", ui_canvas_ignores_opaque_psd_flat_cache_for_first_paint_transparency},
      {"ui_top_menu_items_highlight_on_hover", ui_top_menu_items_highlight_on_hover},
      {"ui_save_as_dialog_lists_recent_files", ui_save_as_dialog_lists_recent_files},
      {"ui_open_recent_lists_every_file_in_one_scrolling_list", ui_open_recent_lists_every_file_in_one_scrolling_list},
      {"ui_open_recent_filter_narrows_entries_and_opens_first_match", ui_open_recent_filter_narrows_entries_and_opens_first_match},
      {"ui_open_dialog_remembers_last_filter", ui_open_dialog_remembers_last_filter},
      {"ui_open_failed_box_names_the_file", ui_open_failed_box_names_the_file},
      {"ui_web_desktop_only_commands_offer_the_desktop_version",
       ui_web_desktop_only_commands_offer_the_desktop_version},
      {"ui_web_leave_prompt_tracks_unsaved_documents", ui_web_leave_prompt_tracks_unsaved_documents},
      {"ui_open_by_content_when_the_extension_is_wrong", ui_open_by_content_when_the_extension_is_wrong},
      {"ui_pdn_files_open_with_layers_and_by_content", ui_pdn_files_open_with_layers_and_by_content},
      {"ui_open_recent_folders_list_two_hundred_folders_with_filter", ui_open_recent_folders_list_two_hundred_folders_with_filter},
      {"ui_recent_file_context_menu_copies_path", ui_recent_file_context_menu_copies_path},
      {"ui_recent_folder_context_menu_copies_path_and_offers_explorer", ui_recent_folder_context_menu_copies_path_and_offers_explorer},
      {"ui_save_as_remembers_last_save_directory_between_windows", ui_save_as_remembers_last_save_directory_between_windows},
      {"ui_open_remembers_last_directory_and_lists_recent_folders", ui_open_remembers_last_directory_and_lists_recent_folders},
      {"ui_network_mount_classification_uses_deepest_mount_point", ui_network_mount_classification_uses_deepest_mount_point},
  };
}
