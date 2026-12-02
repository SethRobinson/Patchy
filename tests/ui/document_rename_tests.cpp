// Rename File on the document tab's context menu (docs/document-tabs.md): the file is
// renamed on disk in its folder, never over another file; the session takes the new
// path and title without being marked saved; recent files keep the entry's place; the
// recovery sidecar follows; a case-only change works; bad names are refused inline.
// Every test drives the real menu and dialog.
// Also the menu's Duplicate Document and Copy Image to Clipboard (local-074), which act on
// the clicked tab's document whether or not it is the active one.
#include "core/document.hpp"
#include "core/document_recovery_store.hpp"
#include "core/pixel_depth.hpp"
#include "psd/psd_document_io.hpp"
#include "support/path_utils.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/document_float_window.hpp"
#include "ui/document_path_label.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/theme_manager.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScopeGuard>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QToolTip>
#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;

// A fresh, empty test-artifacts/rename-file/<leaf> folder (absolute, '/' separators).
QString fresh_folder(const QString& leaf) {
  const auto dir = std::filesystem::path("test-artifacts") / "rename-file" / leaf.toStdString();
  remove_test_scratch_dir(QString::fromStdString(dir.generic_string()));
  std::filesystem::create_directories(dir);
  return QFileInfo(QString::fromStdString(dir.generic_string())).absoluteFilePath();
}

// An 8x6 layer: `color` on the left half, white on the right, so a flip changes it.
void write_psd(const QString& path, QColor color) {
  patchy::Document document(8, 6, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(8, 6, patchy::PixelFormat::rgba8(), QColor(Qt::white));
  for (int y = 0; y < 6; ++y) {
    for (int x = 0; x < 4; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(color.red());
      px[1] = static_cast<std::uint8_t>(color.green());
      px[2] = static_cast<std::uint8_t>(color.blue());
    }
  }
  document.add_pixel_layer("Paint", std::move(pixels));
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(path));
}

QColor saved_corner(const QString& path) {
  const auto document = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(path));
  if (document.layers().empty()) return {};
  const auto* px = document.layers().front().pixels().pixel(0, 0);
  return QColor(px[0], px[1], px[2]);
}

QByteArray file_bytes(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QStringList folder_entries(const QString& folder) {
  return QDir(folder).entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
}

struct MenuProbe {
  bool seen{false};
  bool rename_present{false};
  bool rename_enabled{false};
};

// Opens the context menu of `tab_index` and records Rename File's state. With
// `trigger`, Rename File runs (its dialog is a nested modal loop, so `on_dialog` must
// drive it: it is called once, from a polling timer, with the open dialog). Nothing
// here throws inside Qt's event dispatch; the caller asserts on what was recorded.
MenuProbe open_tab_menu(patchy::ui::MainWindow& window, int tab_index, bool trigger,
                        const std::function<void(QDialog&)>& on_dialog = {}, const std::string& menu_capture = {}) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* tab_bar = tabs != nullptr ? tabs->findChild<QTabBar*>() : nullptr;
  MenuProbe probe;
  if (tab_bar == nullptr) {
    return probe;
  }
  QTimer dialog_driver;
  dialog_driver.setInterval(10);
  bool dialog_driven = false;
  QObject::connect(&dialog_driver, &QTimer::timeout, [&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyRenameFileDialog"));
    if (dialog == nullptr || !dialog->isVisible() || dialog_driven) {
      return;
    }
    dialog_driven = true;
    dialog_driver.stop();
    if (on_dialog) {
      on_dialog(*dialog);
    }
    if (dialog->isVisible()) {
      dialog->reject();
    }
  });
  QTimer::singleShot(0, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("documentTabContextMenu")) {
        continue;
      }
      probe.seen = true;
      QAction* rename = nullptr;
      for (auto* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("documentTabRenameFileAction")) {
          rename = action;
        }
      }
      probe.rename_present = rename != nullptr && rename->isVisible();
      probe.rename_enabled = rename != nullptr && rename->isEnabled();
      if (!menu_capture.empty()) {
        if (rename != nullptr) {
          menu->setActiveAction(rename);
        }
        save_widget_artifact(menu_capture, *menu);
      }
      if (trigger && rename != nullptr && rename->isEnabled()) {
        dialog_driver.start();
        rename->trigger();
      }
      menu->close();
      return;
    }
  });
  const auto point = tab_bar->tabRect(tab_index).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, tab_bar->mapToGlobal(point));
  QApplication::sendEvent(tab_bar, &event);
  QApplication::processEvents();
  dialog_driver.stop();
  return probe;
}

QLineEdit* name_edit(QDialog& dialog) { return dialog.findChild<QLineEdit*>(QStringLiteral("renameFileNameEdit")); }

QLabel* problem_label(QDialog& dialog) { return dialog.findChild<QLabel*>(QStringLiteral("renameFileProblemLabel")); }

QPushButton* ok_button(QDialog& dialog) {
  auto* buttons = dialog.findChild<QDialogButtonBox*>();
  return buttons != nullptr ? buttons->button(QDialogButtonBox::Ok) : nullptr;
}

// Types `stem` and presses Rename. Returns the inline problem text left showing
// (empty when none showed).
QString type_and_rename(QDialog& dialog, const QString& stem) {
  auto* edit = name_edit(dialog);
  auto* ok = ok_button(dialog);
  if (edit == nullptr || ok == nullptr) {
    return QStringLiteral("<missing controls>");
  }
  edit->setText(stem);
  if (ok->isEnabled()) {
    ok->click();
  }
  auto* label = problem_label(dialog);
  return label != nullptr && !label->isHidden() ? label->text() : QString();
}

int open_and_find_tab(patchy::ui::MainWindow& window, const QString& path) {
  MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  return tabs != nullptr ? tabs->currentIndex() : -1;
}

QString tab_text(patchy::ui::MainWindow& window, int index) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  return tabs != nullptr ? tabs->tabText(index) : QString();
}

QString tab_tooltip(patchy::ui::MainWindow& window, int index) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  return tabs != nullptr ? tabs->tabToolTip(index) : QString();
}

void activate_tab(patchy::ui::MainWindow& window, int index) {
  if (auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs")); tabs != nullptr) {
    tabs->setCurrentIndex(index);
  }
  QApplication::processEvents();
}

// Resizes the label and delivers the resize now: the Properties panel may sit in a hidden
// tab, where Qt holds a resize event back until the widget shows.
void resize_label(QLabel& label, int width) {
  const auto old_size = label.size();
  label.resize(width, label.height());
  QResizeEvent event(label.size(), old_size);
  QApplication::sendEvent(&label, &event);
}

patchy::ui::DocumentPathLabel* path_label(patchy::ui::MainWindow& window) {
  // findChild<QLabel*>, then a cast: DocumentPathLabel has no Q_OBJECT, which newer Qt's
  // findChild requires of the class it is given.
  return dynamic_cast<patchy::ui::DocumentPathLabel*>(
      window.findChild<QLabel*>(QStringLiteral("documentPathLabel")));
}

QStringList stored_recent_files() {
  auto settings = patchy::ui::app_settings();
  settings.sync();
  return settings.value(QStringLiteral("recentFiles")).toStringList();
}

}  // namespace

// The whole path: the file moves, the session follows (path, title, tab text), the
// document stays modified, recent files keep the entry where it was, the recovery
// sidecar names the new file, and the next Save writes to the new name.
void ui_document_tab_rename_file_updates_path_title_recent_and_recovery() {
  const auto folder = fresh_folder(QStringLiteral("basic"));
  const auto old_path = QDir(folder).filePath(QStringLiteral("holiday.psd"));
  const auto new_path = QDir(folder).filePath(QStringLiteral("holiday final.psd"));
  write_psd(old_path, QColor(200, 40, 40));

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto tab = open_and_find_tab(window, old_path);
  CHECK(tab >= 0);
  CHECK(MainWindowTestAccess::active_session_path(window) == old_path);

  // The entry sits between two others; a rename must not move it to the top.
  const auto before = QDir(folder).filePath(QStringLiteral("before.psd"));
  const auto after = QDir(folder).filePath(QStringLiteral("after.psd"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{before, old_path, after});
    settings.sync();
  }

  // Unsaved edits, and a recovery copy that names the old file.
  require_action_by_text(window, QStringLiteral("Flip Layer Horizontal"))->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  const auto session_id = MainWindowTestAccess::session_id_for_canvas(window, require_canvas(window));
  CHECK(!window.write_recovery_now(true).isEmpty());
  const auto sidecar_for_session = [&window, session_id]() -> std::optional<patchy::recovery::RecoveryEntry> {
    for (const auto& entry : window.list_recovery_entries()) {
      if (entry.file_stem == std::to_string(session_id)) return entry;
    }
    return std::nullopt;
  };
  const auto old_sidecar = sidecar_for_session();
  CHECK(old_sidecar.has_value() &&
        old_sidecar->original_path == patchy::path_to_utf8(patchy::ui::to_filesystem_path(old_path)));

  QString initial_stem;
  QString initial_selection;
  QString extension_text;
  QString problem;
  const auto probe = open_tab_menu(window, tab, true, [&](QDialog& dialog) {
    if (auto* edit = name_edit(dialog); edit != nullptr) {
      initial_stem = edit->text();
      initial_selection = edit->selectedText();
    }
    if (auto* label = dialog.findChild<QLabel*>(QStringLiteral("renameFileExtensionLabel")); label != nullptr) {
      extension_text = label->text();
    }
    problem = type_and_rename(dialog, QStringLiteral("holiday final"));
  });
  CHECK(probe.seen && probe.rename_present && probe.rename_enabled);
  CHECK(initial_stem == QStringLiteral("holiday"));
  CHECK(initial_selection == QStringLiteral("holiday"));
  CHECK(extension_text == QStringLiteral(".psd"));
  CHECK(problem.isEmpty());

  CHECK(!QFileInfo::exists(old_path));
  CHECK(QFileInfo::exists(new_path));
  CHECK(MainWindowTestAccess::active_session_path(window) == new_path);
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("holiday final.psd"));
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  CHECK(tab_text(window, tab) == QStringLiteral("holiday final.psd*"));
  CHECK(window.windowTitle().startsWith(QStringLiteral("holiday final.psd")));
  CHECK(stored_recent_files() == QStringList({before, new_path, after}));

  const auto new_sidecar = sidecar_for_session();
  CHECK(new_sidecar.has_value());
  if (new_sidecar.has_value() && old_sidecar.has_value()) {
    CHECK(new_sidecar->original_path == patchy::path_to_utf8(patchy::ui::to_filesystem_path(new_path)));
    CHECK(new_sidecar->title == "holiday final.psd");
    CHECK(new_sidecar->saved_at_unix_ms == old_sidecar->saved_at_unix_ms);
  }

  // Save writes the kept edits (the flip) to the new name, and the old name stays gone.
  CHECK(saved_corner(new_path) == QColor(200, 40, 40));
  CHECK(MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(!QFileInfo::exists(old_path));
  CHECK(saved_corner(new_path) == QColor(Qt::white));
  CHECK(folder_entries(folder) == QStringList({QStringLiteral("holiday final.psd")}));
}

// A name another file already has is refused inline: the dialog stays open, both
// files keep their bytes, and the document keeps its path.
void ui_document_tab_rename_file_refuses_existing_target() {
  const auto folder = fresh_folder(QStringLiteral("existing"));
  const auto source = QDir(folder).filePath(QStringLiteral("first.psd"));
  const auto other = QDir(folder).filePath(QStringLiteral("second.psd"));
  write_psd(source, QColor(200, 40, 40));
  write_psd(other, QColor(40, 200, 90));
  const auto source_bytes = file_bytes(source);
  const auto other_bytes = file_bytes(other);

  patchy::ui::MainWindow window;
  show_window(window);
  const auto tab = open_and_find_tab(window, source);
  QString problem;
  bool still_open = false;
  open_tab_menu(window, tab, true, [&](QDialog& dialog) {
    problem = type_and_rename(dialog, QStringLiteral("second"));
    still_open = dialog.isVisible();
    capture_widget_artifact("rename_file_dialog_target_exists", dialog);
  });
  CHECK(still_open);
  CHECK(problem.contains(QStringLiteral("already exists")));
  CHECK(problem.contains(QStringLiteral("second.psd")));
  CHECK(file_bytes(source) == source_bytes);
  CHECK(file_bytes(other) == other_bytes);
  CHECK(MainWindowTestAccess::active_session_path(window) == source);
  CHECK(folder_entries(folder) == QStringList({QStringLiteral("first.psd"), QStringLiteral("second.psd")}));
}

// photo.psd to Photo.psd: on a case-insensitive file system (Windows, default macOS)
// the target "exists" because it is the same file; the rename must still happen.
void ui_document_tab_rename_file_changes_case_only() {
  const auto folder = fresh_folder(QStringLiteral("case"));
  const auto old_path = QDir(folder).filePath(QStringLiteral("photo.psd"));
  write_psd(old_path, QColor(10, 120, 220));
  const auto bytes = file_bytes(old_path);

  patchy::ui::MainWindow window;
  show_window(window);
  const auto tab = open_and_find_tab(window, old_path);
  QString problem;
  open_tab_menu(window, tab, true, [&](QDialog& dialog) { problem = type_and_rename(dialog, QStringLiteral("Photo")); });
  CHECK(problem.isEmpty());
  CHECK(folder_entries(folder) == QStringList({QStringLiteral("Photo.psd")}));
  const auto new_path = QDir(folder).filePath(QStringLiteral("Photo.psd"));
  CHECK(file_bytes(new_path) == bytes);
  CHECK(MainWindowTestAccess::active_session_path(window) == new_path);
  CHECK(tab_text(window, tab) == QStringLiteral("Photo.psd"));
}

// Names that cannot be files are refused while typing (OK disabled, the reason shown),
// an unchanged name closes with nothing done, and nothing touches the disk.
void ui_document_tab_rename_file_rejects_invalid_names() {
  const auto folder = fresh_folder(QStringLiteral("invalid"));
  const auto path = QDir(folder).filePath(QStringLiteral("keep.psd"));
  write_psd(path, QColor(90, 90, 90));
  const auto bytes = file_bytes(path);

  patchy::ui::MainWindow window;
  show_window(window);
  const auto tab = open_and_find_tab(window, path);
  QStringList invalid{QString(), QStringLiteral("   "), QStringLiteral("a/b"), QStringLiteral("a\\b"),
                      QStringLiteral(".."),  QStringLiteral(". ."), QStringLiteral("CON"), QStringLiteral("nul"),
                      QStringLiteral("Com1"), QStringLiteral("lpt9"), QStringLiteral("tab\there"),
                      QString(260, QLatin1Char('x'))};
#ifdef Q_OS_WIN
  invalid << QStringLiteral("what?") << QStringLiteral("a:b") << QStringLiteral("a*b") << QStringLiteral("q\"t")
          << QStringLiteral("pipe|") << QStringLiteral("<x>");
#endif
  QStringList accepted_invalid;
  bool valid_name_enabled = false;
  bool valid_name_clears_problem = false;
  bool same_name_closed = false;
  open_tab_menu(window, tab, true, [&](QDialog& dialog) {
    auto* edit = name_edit(dialog);
    auto* ok = ok_button(dialog);
    auto* label = problem_label(dialog);
    if (edit == nullptr || ok == nullptr || label == nullptr) {
      accepted_invalid << QStringLiteral("<missing controls>");
      return;
    }
    for (const auto& name : invalid) {
      edit->setText(name);
      if (ok->isEnabled() || label->isHidden() || label->text().isEmpty()) {
        accepted_invalid << name;
      }
    }
    edit->setText(QStringLiteral("fine name (2)"));
    valid_name_enabled = ok->isEnabled();
    valid_name_clears_problem = label->isHidden();
    // Back to the current name: Rename closes the dialog and changes nothing.
    edit->setText(QStringLiteral("keep"));
    ok->click();
    same_name_closed = !dialog.isVisible();
  });
  CHECK(accepted_invalid.isEmpty());
  if (!accepted_invalid.isEmpty()) {
    std::cerr << "accepted: " << accepted_invalid.join(QStringLiteral(" | ")).toStdString() << '\n';
  }
  CHECK(valid_name_enabled);
  CHECK(valid_name_clears_problem);
  CHECK(same_name_closed);
  CHECK(folder_entries(folder) == QStringList({QStringLiteral("keep.psd")}));
  CHECK(file_bytes(path) == bytes);
  CHECK(MainWindowTestAccess::active_session_path(window) == path);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
}

// A never-saved document has no file to rename: the item shows, disabled.
void ui_document_tab_rename_file_disabled_without_a_file() {
  const auto folder = fresh_folder(QStringLiteral("disabled"));
  const auto path = QDir(folder).filePath(QStringLiteral("saved.psd"));
  write_psd(path, QColor(30, 30, 160));

  patchy::ui::MainWindow window;
  show_window(window);  // Tab 0: the untitled startup document.
  const auto untitled = open_tab_menu(window, 0, false);
  CHECK(untitled.seen && untitled.rename_present);
  CHECK(!untitled.rename_enabled);
  const auto tab = open_and_find_tab(window, path);
  const auto saved = open_tab_menu(window, tab, false);
  CHECK(saved.rename_present && saved.rename_enabled);
}

// Non-ASCII folder and names on both sides of the rename (tests/unicode_path_names.hpp).
void ui_document_tab_rename_file_handles_unicode_paths() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"rename-file");
  const auto old_fs = dir / patchy::test::unicode_path_piece(patchy::test::kUnicodePathStems[0]);
  const auto old_path = QFileInfo(patchy::ui::to_qstring(old_fs) + QStringLiteral(".psd")).absoluteFilePath();
  const auto new_stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  write_psd(old_path, QColor(250, 160, 20));
  const auto bytes = file_bytes(old_path);

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto tab = open_and_find_tab(window, old_path);
  CHECK(MainWindowTestAccess::active_session_path(window) == old_path);
  QString problem;
  open_tab_menu(window, tab, true, [&](QDialog& dialog) { problem = type_and_rename(dialog, new_stem); });
  CHECK(problem.isEmpty());
  const auto new_path = QFileInfo(old_path).dir().filePath(new_stem + QStringLiteral(".psd"));
  std::error_code error;
  CHECK(std::filesystem::is_regular_file(patchy::ui::to_filesystem_path(new_path), error));
  CHECK(!std::filesystem::exists(patchy::ui::to_filesystem_path(old_path), error));
  CHECK(file_bytes(new_path) == bytes);
  CHECK(MainWindowTestAccess::active_session_path(window) == new_path);
  CHECK(MainWindowTestAccess::active_session_title(window) == new_stem + QStringLiteral(".psd"));
  CHECK(stored_recent_files().value(0) == new_path);
}

// local-032: two open files with one name, from two folders (one with a non-ASCII name).
// Each tab's tooltip holds its own full path (native separators) and the Properties
// panel's File line shows the active one's; both follow Save As and Rename File; an
// untitled document says it is not saved yet; a narrow panel elides the middle.
void ui_document_tab_path_tooltip_tells_same_names_apart() {
  const auto folder_a = fresh_folder(QStringLiteral("same-name-a"));
  const auto unicode_dir = patchy::test::unicode_artifact_dir(u8"same-name-b") /
                           patchy::test::unicode_path_piece(patchy::test::kUnicodePathStems[1]);
  std::filesystem::create_directories(unicode_dir);
  const auto folder_b = QFileInfo(patchy::ui::to_qstring(unicode_dir)).absoluteFilePath();
  const auto path_a = QDir(folder_a).filePath(QStringLiteral("apple.psd"));
  const auto path_b = QDir(folder_b).filePath(QStringLiteral("apple.psd"));
  write_psd(path_a, QColor(200, 40, 40));
  write_psd(path_b, QColor(40, 200, 40));

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  patchy::ui::MainWindow window;
  show_window(window);  // Tab 0: the untitled startup document.
  CHECK(tab_tooltip(window, 0) == QStringLiteral("Not saved yet"));
  auto* label = path_label(window);
  CHECK(label != nullptr);
  if (label == nullptr) {
    return;
  }
  CHECK(label->path().isEmpty());
  CHECK(label->text() == QStringLiteral("File: Not saved yet"));

  const auto tab_a = open_and_find_tab(window, path_a);
  const auto tab_b = open_and_find_tab(window, path_b);
  CHECK(tab_a > 0 && tab_b > 0 && tab_a != tab_b);
  CHECK(tab_text(window, tab_a) == tab_text(window, tab_b));
  CHECK(tab_tooltip(window, tab_a) == QDir::toNativeSeparators(path_a));
  CHECK(tab_tooltip(window, tab_b) == QDir::toNativeSeparators(path_b));
  CHECK(!label->isHidden());
  CHECK(label->path() == QDir::toNativeSeparators(path_b));
  CHECK(label->toolTip() == QDir::toNativeSeparators(path_b));
  activate_tab(window, tab_a);
  CHECK(label->path() == QDir::toNativeSeparators(path_a));
  // Wide enough: the whole path shows and can be selected.
  resize_label(*label, 4000);
  CHECK(!label->elided());
  CHECK(label->text() == QStringLiteral("File: ") + QDir::toNativeSeparators(path_a));
  CHECK(label->textInteractionFlags() == Qt::TextSelectableByMouse);
  // Too narrow: the middle is elided, the tooltip keeps the whole path.
  resize_label(*label, 120);
  CHECK(label->elided());
  CHECK(label->text().startsWith(QStringLiteral("File: ")));
  CHECK(label->text().contains(QChar(0x2026)));
  CHECK(label->textInteractionFlags() == Qt::NoTextInteraction);
  CHECK(label->toolTip() == QDir::toNativeSeparators(path_a));

  // Save As moves the tab and the File line to the new file.
  const auto saved_as = QDir(folder_a).filePath(QStringLiteral("apple copy.psd"));
  CHECK(MainWindowTestAccess::save_document_to_path(window, saved_as));
  QApplication::processEvents();
  CHECK(tab_tooltip(window, tab_a) == QDir::toNativeSeparators(saved_as));
  CHECK(label->path() == QDir::toNativeSeparators(saved_as));

  // Rename File on the other (background) tab updates its tooltip; the File line follows
  // the active document only.
  QString problem;
  open_tab_menu(window, tab_b, true,
                [&](QDialog& dialog) { problem = type_and_rename(dialog, QStringLiteral("apple renamed")); });
  CHECK(problem.isEmpty());
  const auto renamed = QDir(folder_b).filePath(QStringLiteral("apple renamed.psd"));
  CHECK(tab_tooltip(window, tab_b) == QDir::toNativeSeparators(renamed));
  CHECK(label->path() == QDir::toNativeSeparators(saved_as));
  activate_tab(window, tab_b);
  CHECK(label->path() == QDir::toNativeSeparators(renamed));
  activate_tab(window, 0);
  CHECK(label->path().isEmpty());
  CHECK(label->text() == QStringLiteral("File: Not saved yet"));
}

// Review captures for the desk card (build\issue-shots\local-032): the Properties panel's
// File line and a document tab's path tooltip, Dark and Light. The shown path is a sample,
// set on the widgets right before each capture, so no build-machine path reaches an image.
void ui_document_tab_path_tooltip_review_captures() {
  const auto folder = fresh_folder(QStringLiteral("path-captures"));
  const auto path = QDir(folder).filePath(QStringLiteral("apple-worm-layers.psd"));
  write_psd(path, QColor(180, 40, 40));
  const auto sample = QStringLiteral("D:\\Pictures\\Clients\\Orchard 2026\\apple-worm-layers.psd");
  ColorSchemeRestorer restore_scheme;
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(scheme);
    const std::string suffix = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    patchy::ui::MainWindow window;
    show_window(window);
    const auto tab = open_and_find_tab(window, path);
    auto* label = path_label(window);
    auto* panel = window.findChild<QWidget*>(QStringLiteral("propertiesPanel"));
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
    CHECK(label != nullptr && panel != nullptr && tabs != nullptr && tab >= 0);
    if (label == nullptr || panel == nullptr || tabs == nullptr || tab < 0) {
      return;
    }
    label->set_path(QStringLiteral("File: %1"), sample, QString());
    QApplication::processEvents();
    save_widget_artifact("document_path_properties_" + suffix, *panel);

    // The tab bar with the tab's tooltip under the hovered tab, as the user sees it.
    tabs->setTabToolTip(tab, sample);
    auto* bar = tabs->tabBar();
    const auto bar_image = bar->grab().toImage();
    const auto tab_rect = bar->tabRect(tab);
    QToolTip::hideText();
    QApplication::processEvents();
    QToolTip::showText(bar->mapToGlobal(tab_rect.bottomLeft() + QPoint(12, 4)), sample, bar);
    QApplication::processEvents();
    QImage tip;
    for (auto* top : QApplication::topLevelWidgets()) {
      if (top->inherits("QTipLabel") && top->isVisible()) {
        tip = top->grab().toImage();
      }
    }
    QToolTip::hideText();
    QApplication::processEvents();
    CHECK(!tip.isNull());
    if (tip.isNull()) {
      return;
    }
    const auto tip_origin = QPoint(tab_rect.left() + 12, bar_image.height() + 4);
    QImage composed(std::max(bar_image.width(), tip_origin.x() + tip.width() + 8), tip_origin.y() + tip.height() + 8,
                    QImage::Format_ARGB32_Premultiplied);
    composed.fill(window.palette().window().color());
    {
      QPainter painter(&composed);
      painter.drawImage(QPoint(0, 0), bar_image);
      painter.drawImage(tip_origin, tip);
    }
    std::filesystem::create_directories("test-artifacts");
    CHECK(composed.save(
        QStringLiteral("test-artifacts/document_path_tab_tooltip_%1.png").arg(QString::fromStdString(suffix))));
  }
}

// Review captures for the issue desk: the tab menu with the item and the dialog, in
// Dark and Light (build\issue-shots\rename-file).
void ui_document_tab_rename_file_review_captures() {
  const auto folder = fresh_folder(QStringLiteral("captures"));
  const auto path = QDir(folder).filePath(QStringLiteral("beach sunset.psd"));
  write_psd(path, QColor(240, 140, 60));
  ColorSchemeRestorer restore_scheme;
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(scheme);
    const std::string suffix = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    patchy::ui::MainWindow window;
    show_window(window);
    const auto tab = open_and_find_tab(window, path);
    const auto probe = open_tab_menu(window, tab, false, {}, "rename_file_tab_menu_" + suffix);
    CHECK(probe.rename_enabled);
    bool captured = false;
    open_tab_menu(window, tab, true, [&](QDialog& dialog) {
      if (auto* edit = name_edit(dialog); edit != nullptr) {
        edit->selectAll();
      }
      capture_widget_artifact("rename_file_dialog_" + suffix, dialog);
      if (auto* edit = name_edit(dialog); edit != nullptr) {
        edit->setText(QStringLiteral("beach?"));
#ifndef Q_OS_WIN
        edit->setText(QStringLiteral("CON"));
#endif
      }
      capture_widget_artifact("rename_file_dialog_invalid_" + suffix, dialog);
      captured = true;
    });
    CHECK(captured);
  }
}

// ---- Duplicate Document and Copy Image to Clipboard (local-074) ----

namespace {

constexpr int kGardenWidth = 240;
constexpr int kGardenHeight = 160;
const QColor kGardenSky(60, 120, 220);
const QColor kGardenSun(250, 210, 40);
const QColor kGardenNotes(220, 30, 30);

// A 240x160 document, bottom to top: "Sky" (blue over the left two thirds, the rest left
// transparent), "Sun" (a yellow block) and "Notes", hidden, red over the whole canvas. A
// copy that composited the hidden layer would be red everywhere and opaque on the right.
void write_garden_psd(const QString& path) {
  const auto format = patchy::PixelFormat::rgba8();
  const auto block = [&](QRect rect, QColor color) {
    auto pixels = solid_pixels(kGardenWidth, kGardenHeight, format, QColor(0, 0, 0, 0));
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
      for (int x = rect.left(); x <= rect.right(); ++x) {
        auto* px = pixels.pixel(x, y);
        px[0] = static_cast<std::uint8_t>(color.red());
        px[1] = static_cast<std::uint8_t>(color.green());
        px[2] = static_cast<std::uint8_t>(color.blue());
        px[3] = 255;
      }
    }
    return pixels;
  };
  patchy::Document document(kGardenWidth, kGardenHeight, format);
  document.add_pixel_layer("Sky", block(QRect(0, 0, 160, kGardenHeight), kGardenSky));
  document.add_pixel_layer("Sun", block(QRect(100, 20, 40, 40), kGardenSun));
  document.add_pixel_layer("Notes", block(QRect(0, 0, kGardenWidth, kGardenHeight), kGardenNotes)).set_visible(false);
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(path));
}

// What all the visible layers of `document` show, whole canvas, alpha kept.
QImage composite_of(const patchy::Document& document) {
  return patchy::ui::qimage_from_document_rect(document, QRect(0, 0, document.width(), document.height()), true)
      .convertToFormat(QImage::Format_RGBA8888);
}

// The same picture: fully transparent pixels count as equal whatever color they carry.
bool same_picture(const QImage& a, const QImage& b) {
  if (a.isNull() || a.size() != b.size()) {
    return false;
  }
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x) {
      const auto pa = a.pixelColor(x, y);
      const auto pb = b.pixelColor(x, y);
      if (pa.alpha() != pb.alpha() || (pa.alpha() != 0 && pa != pb)) {
        return false;
      }
    }
  }
  return true;
}

QStringList layer_names_and_eyes(const patchy::Document& document) {
  QStringList rows;
  for (const auto& layer : document.layers()) {
    rows << QString::fromStdString(layer.name()) + (layer.visible() ? QStringLiteral(":shown") : QStringLiteral(":hidden"));
  }
  return rows;
}

struct TabMenuEntry {
  bool menu_seen{false};
  bool present{false};
  bool enabled{false};
  QString text;
  QStringList order;  // objectNames, "-" for a separator
  QStringList texts;  // every entry's text, in order
  QString active_title;  // the active document while the menu was open
  QPoint menu_position;  // global, where the menu opened
  QImage menu_image;
};

// Records the open document menu `menu_name`, optionally captures it with `object_name`
// highlighted, runs that entry with `trigger`, and closes the menu. False while no such
// menu is open.
bool drive_document_menu(patchy::ui::MainWindow& window, const QString& menu_name, const QString& object_name,
                         bool trigger, const std::string& menu_capture, TabMenuEntry& entry) {
  for (auto* widget : QApplication::topLevelWidgets()) {
    auto* menu = qobject_cast<QMenu*>(widget);
    if (menu == nullptr || menu->objectName() != menu_name || !menu->isVisible()) {
      continue;
    }
    entry.menu_seen = true;
    entry.active_title = MainWindowTestAccess::active_session_title(window);
    entry.menu_position = menu->pos();
    QAction* found = nullptr;
    for (auto* action : menu->actions()) {
      entry.order << (action->isSeparator() ? QStringLiteral("-") : action->objectName());
      entry.texts << action->text();
      if (action->objectName() == object_name) {
        found = action;
      }
    }
    entry.present = found != nullptr && found->isVisible();
    entry.enabled = found != nullptr && found->isEnabled();
    entry.text = found != nullptr ? found->text() : QString();
    if (found != nullptr) {
      menu->setActiveAction(found);
    }
    if (!menu_capture.empty()) {
      save_widget_artifact(menu_capture, *menu);
    }
    entry.menu_image = menu->grab().toImage();
    if (trigger && found != nullptr && found->isEnabled()) {
      found->trigger();
    }
    menu->close();
    return true;
  }
  return false;
}

// The same for a floated document's menu, opened as a right-click on its title bar opens
// it. The menu runs its own event loop, so the driver is armed first.
TabMenuEntry use_float_menu_entry(patchy::ui::MainWindow& window, patchy::ui::DocumentFloatWindow& float_window,
                                  const QString& object_name, bool trigger, const std::string& menu_capture = {}) {
  TabMenuEntry entry;
  QTimer::singleShot(0, [&] {
    drive_document_menu(window, QStringLiteral("documentFloatContextMenu"), object_name, trigger, menu_capture, entry);
  });
  float_window.show_document_menu(float_window.mapToGlobal(QPoint(40, 4)));
  QApplication::processEvents();
  QApplication::processEvents();
  return entry;
}

patchy::ui::DocumentFloatWindow* only_float_window(patchy::ui::MainWindow& window) {
  const auto floats = window.findChildren<patchy::ui::DocumentFloatWindow*>(QStringLiteral("documentFloatWindow"));
  for (auto* candidate : floats) {
    if (candidate->canvas() != nullptr) {
      return candidate;
    }
  }
  return nullptr;
}

// Opens the context menu of `tab_index`, records `object_name`'s entry and, with
// `trigger`, runs it. The commands run once the menu has closed, so events are pumped
// after it. With `menu_capture`, the menu is saved with the entry highlighted.
TabMenuEntry use_tab_menu_entry(patchy::ui::MainWindow& window, int tab_index, const QString& object_name, bool trigger,
                                const std::string& menu_capture = {}) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* tab_bar = tabs != nullptr ? tabs->findChild<QTabBar*>() : nullptr;
  TabMenuEntry entry;
  if (tab_bar == nullptr) {
    return entry;
  }
  QTimer::singleShot(0, [&] {
    drive_document_menu(window, QStringLiteral("documentTabContextMenu"), object_name, trigger, menu_capture, entry);
  });
  const auto point = tab_bar->tabRect(tab_index).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, tab_bar->mapToGlobal(point));
  QApplication::sendEvent(tab_bar, &event);
  QApplication::processEvents();
  QApplication::processEvents();
  return entry;
}

patchy::ui::CanvasWidget* tab_canvas(patchy::ui::MainWindow& window, int index) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  return tabs != nullptr ? dynamic_cast<patchy::ui::CanvasWidget*>(tabs->widget(index)) : nullptr;
}

void undo_everything(patchy::ui::MainWindow& window) {
  for (int guard = 0; guard < 64 && MainWindowTestAccess::active_session_undo_depth(window) > 0; ++guard) {
    MainWindowTestAccess::undo(window);
  }
  QApplication::processEvents();
}

void redo_everything(patchy::ui::MainWindow& window) {
  for (int guard = 0; guard < 64 && MainWindowTestAccess::active_session_redo_depth(window) > 0; ++guard) {
    require_hotkey_action(window, QStringLiteral("edit.redo"))->trigger();
  }
  QApplication::processEvents();
}

// Duplicate Document on the tab of a document that is not the active one: the new tab
// sits beside it with every layer (the hidden one included), the selection and the undo
// history, has no file and is unsaved. Edits, undo and redo in either document leave the
// other alone, Save on the copy asks for a name, and the original's file is never written.
void ui_document_tab_duplicate_document_is_independent() {
  using patchy::test::ui::scripting_support::run_script;
  const auto folder = fresh_folder(QStringLiteral("duplicate"));
  const auto path = QDir(folder).filePath(QStringLiteral("garden.psd"));
  write_garden_psd(path);
  const auto file_before = file_bytes(path);
  CHECK(!file_before.isEmpty());

  patchy::ui::MainWindow window;
  show_window(window);  // tab 0: the untitled startup document
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  if (tabs == nullptr) {
    return;
  }
  const auto source_tab = open_and_find_tab(window, path);
  CHECK(source_tab == 1);
  auto* source_canvas = tab_canvas(window, source_tab);
  CHECK(source_canvas != nullptr);
  if (source_canvas == nullptr) {
    return;
  }
  auto& source_document = MainWindowTestAccess::document(window);
  const auto opened = composite_of(source_document);
  CHECK(QColor(opened.pixelColor(10, 10)) == kGardenSky);
  CHECK(opened.pixelColor(200, 80).alpha() == 0);

  // History and a selection for the copy to carry: a green block painted on Sky.
  CHECK(run_script(window, QStringLiteral("var d = app.activeDocument; d.activeLayer = d.layers[0];"
                                          "d.selection.selectRect(0, 100, 50, 40); d.activeLayer.fill('#00c040');")));
  QApplication::processEvents();
  const auto edited = composite_of(source_document);
  CHECK(edited != opened);
  CHECK(QColor(edited.pixelColor(10, 120)) == QColor(0, 192, 64));
  const auto source_undo = MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(source_undo >= 1);
  const auto source_label = MainWindowTestAccess::current_history_label(window);
  const auto source_selection = source_canvas->selected_document_rect();
  CHECK(source_selection == std::optional<QRect>(QRect(0, 100, 50, 40)));

  activate_tab(window, 0);  // the clicked tab is not the active one
  const auto entry = use_tab_menu_entry(window, source_tab, QStringLiteral("documentTabDuplicateAction"), true);
  CHECK(entry.menu_seen && entry.present && entry.enabled);
  CHECK(entry.text == QStringLiteral("Duplicate Document"));
  // Its own group between the window items and the file items; Scan for Watermarks stays last.
  const QStringList expected_order{
      QStringLiteral("documentTabCloseAction"), QStringLiteral("documentTabCloseOthersAction"),
      QStringLiteral("documentTabCloseAllAction"), QStringLiteral("documentTabFloatAction"), QStringLiteral("-"),
      QStringLiteral("documentTabDuplicateAction"), QStringLiteral("documentTabCopyImageAction"), QStringLiteral("-"),
      QStringLiteral("documentTabReopenAction"), QStringLiteral("documentTabRevertAction"),
      QStringLiteral("documentTabRevealAction"), QStringLiteral("documentTabCopyPathAction"),
      QStringLiteral("documentTabRenameFileAction"), QStringLiteral("-"),
      QStringLiteral("documentTabScanForWatermarksAction")};
  if (entry.order != expected_order) {
    std::cerr << "tab menu: " << entry.order.join(QStringLiteral(", ")).toStdString() << '\n';
  }
  CHECK(entry.order == expected_order);

  // The copy: beside its original, active, named after it, without a file, unsaved.
  CHECK(tabs->count() == 3);
  const auto copy_tab = source_tab + 1;
  CHECK(tabs->currentIndex() == copy_tab);
  CHECK(tab_text(window, copy_tab) == QStringLiteral("garden copy.psd*"));
  CHECK(tab_tooltip(window, copy_tab) == QStringLiteral("Not saved yet"));
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden copy.psd"));
  CHECK(MainWindowTestAccess::active_session_path(window).isEmpty());
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  auto* copy_canvas = tab_canvas(window, copy_tab);
  CHECK(copy_canvas != nullptr && copy_canvas != source_canvas && copy_canvas == require_canvas(window));
  auto& copy_document = MainWindowTestAccess::document(window);
  CHECK(&copy_document != &source_document);
  CHECK(layer_names_and_eyes(copy_document) ==
        (QStringList{QStringLiteral("Sky:shown"), QStringLiteral("Sun:shown"), QStringLiteral("Notes:hidden")}));
  CHECK(layer_names_and_eyes(source_document) == layer_names_and_eyes(copy_document));
  CHECK(composite_of(copy_document) == edited);
  CHECK(copy_canvas->selected_document_rect() == source_selection);
  // The original is as it was: same tab, same file, same history.
  CHECK(tab_text(window, source_tab) == QStringLiteral("garden.psd*"));
  CHECK(MainWindowTestAccess::undo_depth_for_canvas(window, source_canvas) ==
        static_cast<std::ptrdiff_t>(source_undo));

  // The history came along: the same steps, the same label, and undo walks back to the
  // opened picture in the copy only.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == source_undo);
  CHECK(MainWindowTestAccess::current_history_label(window) == source_label);
  undo_everything(window);
  CHECK(composite_of(copy_document) == opened);
  CHECK(composite_of(source_document) == edited);
  CHECK(MainWindowTestAccess::undo_depth_for_canvas(window, source_canvas) ==
        static_cast<std::ptrdiff_t>(source_undo));
  // No state of the copy was ever saved, the first one included.
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  redo_everything(window);
  CHECK(composite_of(copy_document) == edited);
  CHECK(composite_of(source_document) == edited);

  // Painting in the copy does not reach the original (copy-on-write pixels detach)...
  CHECK(run_script(window, QStringLiteral("var d = app.activeDocument; d.activeLayer = d.layers[0];"
                                          "d.selection.selectRect(0, 0, 30, 30); d.activeLayer.fill('#ff00ff');")));
  QApplication::processEvents();
  const auto copy_edited = composite_of(copy_document);
  CHECK(QColor(copy_edited.pixelColor(5, 5)) == QColor(255, 0, 255));
  CHECK(composite_of(source_document) == edited);
  // ...showing the hidden layer in the copy leaves it hidden in the original...
  CHECK(run_script(window, QStringLiteral("app.activeDocument.layers[2].visible = true;")));
  QApplication::processEvents();
  CHECK(QColor(composite_of(copy_document).pixelColor(200, 80)) == kGardenNotes);
  CHECK(layer_names_and_eyes(source_document).last() == QStringLiteral("Notes:hidden"));
  CHECK(composite_of(source_document) == edited);
  CHECK(run_script(window, QStringLiteral("app.activeDocument.layers[2].visible = false;")));
  QApplication::processEvents();
  // ...and undoing everything in the original leaves the copy's picture and history alone.
  const auto copy_undo = MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(copy_undo > source_undo);
  activate_tab(window, source_tab);
  undo_everything(window);
  CHECK(composite_of(source_document) == opened);
  CHECK(composite_of(copy_document) == copy_edited);
  CHECK(MainWindowTestAccess::undo_depth_for_canvas(window, copy_canvas) == static_cast<std::ptrdiff_t>(copy_undo));
  redo_everything(window);
  CHECK(composite_of(source_document) == edited);

  // Save on the copy has no file to write: it asks for a name, starting from the copy's.
  activate_tab(window, copy_tab);
  bool asked = false;
  QString suggested;
  when_dialog_visible(QStringLiteral("saveAsFileDialog"), [&](QDialog& dialog) {
    asked = true;
    const auto selected = static_cast<QFileDialog&>(dialog).selectedFiles();
    suggested = selected.isEmpty() ? QString() : QFileInfo(selected.front()).fileName();
    dialog.reject();
  });
  require_action(window, "fileSaveAction")->trigger();
  QApplication::processEvents();
  CHECK(asked);
  CHECK(suggested == QStringLiteral("garden copy.psd"));
  CHECK(MainWindowTestAccess::active_session_path(window).isEmpty());
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  CHECK(file_bytes(path) == file_before);
  CHECK(folder_entries(folder) == QStringList{QStringLiteral("garden.psd")});

  // Saved under its own name it is a file of its own; the original's file is untouched.
  const auto copy_path = QDir(folder).filePath(QStringLiteral("garden copy.psd"));
  CHECK(MainWindowTestAccess::save_document_to_path(window, copy_path));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_path(window) == copy_path);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(file_bytes(path) == file_before);
  const auto saved_copy = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(copy_path));
  CHECK(layer_names_and_eyes(saved_copy) == layer_names_and_eyes(copy_document));
  CHECK(composite_of(saved_copy) == copy_edited);

  // Image > Duplicate Document is the same command for the active document, without a key
  // of its own; names count up against the open tabs, and an untitled document's copy
  // takes " copy" at the end of its name.
  auto* image_action = require_action(window, "imageDuplicateDocumentAction");
  CHECK(image_action->text() == QStringLiteral("D&uplicate Document"));
  CHECK(image_action->shortcut().isEmpty());
  const auto* command = window.hotkey_registry().find_command(QStringLiteral("image.duplicate_document"));
  CHECK(command != nullptr && command->action == image_action);
  activate_tab(window, source_tab);
  image_action->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 4);
  CHECK(tabs->currentIndex() == source_tab + 1);
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden copy 2.psd"));
  CHECK(MainWindowTestAccess::active_session_path(window).isEmpty());
  const auto untitled = tab_text(window, 0);
  activate_tab(window, 0);
  image_action->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 5);
  CHECK(tabs->currentIndex() == 1);
  CHECK(MainWindowTestAccess::active_session_title(window) == untitled + QStringLiteral(" copy"));
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
}

// Copy Image to Clipboard on the tab of a document that is not the active one puts that
// document's picture on the clipboard: the whole canvas whatever is selected, visible
// layers only, transparency kept. The active document, the tool, the clicked document's
// selection and its history stay as they were, and Paste then adds the picture as a layer,
// as after Copy Merged.
void ui_document_tab_copy_image_to_clipboard_copies_the_clicked_document() {
  using patchy::test::ui::scripting_support::run_script;
  const auto folder = fresh_folder(QStringLiteral("copy-image"));
  const auto path = QDir(folder).filePath(QStringLiteral("garden.psd"));
  write_garden_psd(path);

  patchy::ui::MainWindow window;
  show_window(window);  // tab 0: the untitled startup document
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  if (tabs == nullptr) {
    return;
  }
  auto* other_canvas = require_canvas(window);
  const auto other_size = QSize(MainWindowTestAccess::document(window).width(),
                                MainWindowTestAccess::document(window).height());
  CHECK(other_size != QSize(kGardenWidth, kGardenHeight));
  const auto source_tab = open_and_find_tab(window, path);
  auto* source_canvas = tab_canvas(window, source_tab);
  CHECK(source_canvas != nullptr);
  if (source_canvas == nullptr) {
    return;
  }
  auto& source_document = MainWindowTestAccess::document(window);
  // A selection the copy must ignore.
  CHECK(run_script(window, QStringLiteral("app.activeDocument.selection.selectRect(10, 10, 30, 20);")));
  QApplication::processEvents();
  const auto source_selection = source_canvas->selected_document_rect();
  CHECK(source_selection == std::optional<QRect>(QRect(10, 10, 30, 20)));
  const auto source_undo = MainWindowTestAccess::active_session_undo_depth(window);
  const bool source_modified = MainWindowTestAccess::active_session_is_modified(window);
  const auto expected = composite_of(source_document);

  activate_tab(window, 0);
  other_canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  const auto other_layers = MainWindowTestAccess::document(window).layers().size();
  QApplication::clipboard()->clear();
  const auto entry = use_tab_menu_entry(window, source_tab, QStringLiteral("documentTabCopyImageAction"), true);
  CHECK(entry.menu_seen && entry.present && entry.enabled);
  CHECK(entry.text == QStringLiteral("Copy Image to Clipboard"));

  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.size() == QSize(kGardenWidth, kGardenHeight));  // the canvas, not the 30x20 selection
  CHECK(same_picture(copied, expected));
  CHECK(QColor(copied.pixelColor(10, 80)) == kGardenSky);
  CHECK(QColor(copied.pixelColor(120, 40)) == kGardenSun);
  CHECK(copied.pixelColor(200, 80).alpha() == 0);  // no layer there: the hidden one is not copied
  // Nothing else moved.
  CHECK(tabs->count() == 2);
  CHECK(tabs->currentIndex() == 0);
  CHECK(require_canvas(window) == other_canvas);
  CHECK(other_canvas->tool() == patchy::ui::CanvasTool::Marquee);
  CHECK(!other_canvas->has_selection());
  CHECK(source_canvas->selected_document_rect() == source_selection);
  CHECK(MainWindowTestAccess::undo_depth_for_canvas(window, source_canvas) ==
        static_cast<std::ptrdiff_t>(source_undo));
  CHECK(tab_text(window, source_tab).endsWith(QLatin1Char('*')) == source_modified);
  CHECK(MainWindowTestAccess::document(window).layers().size() == other_layers);

  // Paste in the active document adds the copied picture as a layer.
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::document(window).layers().size() == other_layers + 1);
  if (MainWindowTestAccess::document(window).layers().size() == other_layers + 1) {
    const auto bounds = MainWindowTestAccess::document(window).layers().back().bounds();
    CHECK(bounds.width >= 160 && bounds.width <= kGardenWidth && bounds.height == kGardenHeight);
  }

  // Edit > Copy Image to Clipboard is the same command for the active document, without a
  // key of its own.
  auto* edit_action = require_action(window, "editCopyImageToClipboardAction");
  CHECK(edit_action->text() == QStringLiteral("Copy Image to Clipboard"));
  CHECK(edit_action->shortcut().isEmpty());
  const auto* command = window.hotkey_registry().find_command(QStringLiteral("edit.copy_image_to_clipboard"));
  CHECK(command != nullptr && command->action == edit_action);
  edit_action->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->image().size() == other_size);

  // A 16 and a 32-bit document reach other programs as 8-bit display colors with alpha.
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  for (const int bits : {16, 32}) {
    activate_tab(window, source_tab);
    CHECK(run_script(window, QStringLiteral("app.activeDocument.convertBitDepth(%1);").arg(bits)));
    QApplication::processEvents();
    activate_tab(window, 0);
    QApplication::clipboard()->clear();
    const auto deep_entry =
        use_tab_menu_entry(window, source_tab, QStringLiteral("documentTabCopyImageAction"), true);
    CHECK(deep_entry.enabled);
    const auto deep = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
    CHECK(deep.size() == QSize(kGardenWidth, kGardenHeight));
    const auto sky = deep.isNull() ? QColor() : deep.pixelColor(10, 80);
    const auto sun = deep.isNull() ? QColor() : deep.pixelColor(120, 40);
    if (!color_close(sky, kGardenSky, 4) || !color_close(sun, kGardenSun, 4)) {
      std::cout << "  " << bits << "-bit clipboard colors " << sky.name().toStdString() << ' '
                << sun.name().toStdString() << '\n';
    }
    CHECK(color_close(sky, kGardenSky, 4));
    CHECK(color_close(sun, kGardenSun, 4));
    CHECK(!deep.isNull() && deep.pixelColor(200, 80).alpha() == 0);
  }
}

// Review captures for the desk card (local-074), Dark and Light: the tab menu with the two
// new entries, and the window after Duplicate Document, the copy's tab beside its original
// with the same layers in the Layers panel. Only file names show, no folder.
void ui_document_tab_duplicate_review_captures() {
  const auto folder = fresh_folder(QStringLiteral("duplicate-captures"));
  const auto path = QDir(folder).filePath(QStringLiteral("garden.psd"));
  write_garden_psd(path);
  ColorSchemeRestorer restore_scheme;
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(scheme);
    const std::string suffix = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    patchy::ui::MainWindow window;
    show_window(window);
    const auto tab = open_and_find_tab(window, path);
    const auto shown = use_tab_menu_entry(window, tab, QStringLiteral("documentTabDuplicateAction"), false,
                                          "duplicate_document_tab_menu_" + suffix);
    CHECK(shown.present && shown.enabled);
    const auto run = use_tab_menu_entry(window, tab, QStringLiteral("documentTabDuplicateAction"), true);
    CHECK(run.enabled);
    QApplication::processEvents();
    CHECK(tab_text(window, tab + 1) == QStringLiteral("garden copy.psd*"));
    require_canvas(window)->fit_to_view();
    QApplication::processEvents();
    capture_widget_artifact("duplicate_document_window_" + suffix, window);
  }
}

#ifdef Q_OS_WIN
// Patchy's own window as the system draws it, title bar included (PrintWindow renders the
// one window; nothing else on the screen is read).
QImage native_window_image(HWND hwnd) {
  RECT frame{};
  if (hwnd == nullptr || GetWindowRect(hwnd, &frame) == FALSE) {
    return {};
  }
  const int width = frame.right - frame.left;
  const int height = frame.bottom - frame.top;
  if (width <= 0 || height <= 0) {
    return {};
  }
  QImage image(width, height, QImage::Format_RGB32);
  HDC reference = GetDC(nullptr);
  HDC memory = CreateCompatibleDC(reference);
  HBITMAP bitmap = CreateCompatibleBitmap(reference, width, height);
  HGDIOBJ previous = SelectObject(memory, bitmap);
  const bool printed = PrintWindow(hwnd, memory, 2 /* PW_RENDERFULLCONTENT */) != FALSE;
  SelectObject(memory, previous);
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  const bool read = GetDIBits(memory, bitmap, 0, static_cast<UINT>(height), image.bits(), &info, DIB_RGB_COLORS) != 0;
  DeleteObject(bitmap);
  DeleteDC(memory);
  ReleaseDC(nullptr, reference);
  return printed && read ? image : QImage();
}
#endif

// A floated document has no tab, so its window's title bar opens the same menu (Windows:
// a right-click there). The list is the tab menu's with Dock to Tabs in place of Float in
// Window, opening it makes that document the active one, and every entry acts on the
// float's document.
void ui_float_window_document_menu_matches_the_tab_menu() {
  const auto folder = fresh_folder(QStringLiteral("float-menu"));
  const auto path = QDir(folder).filePath(QStringLiteral("garden.psd"));
  write_garden_psd(path);

  patchy::ui::MainWindow window;
  show_window(window);  // tab 0: the untitled startup document
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  if (tabs == nullptr) {
    return;
  }
  const auto untitled = MainWindowTestAccess::active_session_title(window);
  const auto source_tab = open_and_find_tab(window, path);
  const auto garden_picture = composite_of(MainWindowTestAccess::document(window));
  const auto tab_menu = use_tab_menu_entry(window, source_tab, QStringLiteral("documentTabFloatAction"), false);
  CHECK(tab_menu.menu_seen && tab_menu.present);
  CHECK(tab_menu.text == QStringLiteral("Float in Window"));

  MainWindowTestAccess::float_active_document(window);
  QApplication::processEvents();
  auto* float_window = only_float_window(window);
  CHECK(float_window != nullptr);
  if (float_window == nullptr) {
    return;
  }
  CHECK(tabs->count() == 1);
  // Another document is the active one when the title bar is right-clicked.
  MainWindowTestAccess::activate_session(window, 0);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_title(window) == untitled);

  // The same entries in the same order; only the float entry differs.
  const auto float_menu = use_float_menu_entry(window, *float_window, QStringLiteral("documentTabDockAction"), false);
  CHECK(float_menu.menu_seen && float_menu.present && float_menu.enabled);
  CHECK(float_menu.text == QStringLiteral("Dock to Tabs"));
  auto expected_order = tab_menu.order;
  auto expected_texts = tab_menu.texts;
  const auto float_row = expected_order.indexOf(QStringLiteral("documentTabFloatAction"));
  CHECK(float_row == 3);
  if (float_row >= 0) {
    expected_order[float_row] = QStringLiteral("documentTabDockAction");
    expected_texts[float_row] = QStringLiteral("Dock to Tabs");
  }
  if (float_menu.order != expected_order) {
    std::cerr << "float menu: " << float_menu.order.join(QStringLiteral(", ")).toStdString() << '\n';
  }
  CHECK(float_menu.order == expected_order);
  CHECK(float_menu.texts == expected_texts);
  // Opening it made the float's document the active one, as any click on a float does.
  CHECK(float_menu.active_title == QStringLiteral("garden.psd"));
  CHECK(MainWindowTestAccess::active_session_is_floated(window));

  // Copy Image to Clipboard copies the float's picture, not the document that was active.
  MainWindowTestAccess::activate_session(window, 0);
  QApplication::processEvents();
  QApplication::clipboard()->clear();
  CHECK(use_float_menu_entry(window, *float_window, QStringLiteral("documentTabCopyImageAction"), true).enabled);
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(copied.size() == QSize(kGardenWidth, kGardenHeight));
  CHECK(same_picture(copied, garden_picture));

  // Close Others keeps the float and closes the tabbed document.
  CHECK(MainWindowTestAccess::session_count(window) == 2);
  CHECK(use_float_menu_entry(window, *float_window, QStringLiteral("documentTabCloseOthersAction"), true).enabled);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::session_count(window) == 1);
  CHECK(tabs->count() == 0);
  CHECK(only_float_window(window) == float_window);
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden.psd"));
  // With one document left there are no others to close.
  CHECK(!use_float_menu_entry(window, *float_window, QStringLiteral("documentTabCloseOthersAction"), false).enabled);

  // Duplicate Document copies the float's document into a new tab; the float stays.
  CHECK(use_float_menu_entry(window, *float_window, QStringLiteral("documentTabDuplicateAction"), true).enabled);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::session_count(window) == 2);
  CHECK(tabs->count() == 1);
  CHECK(tab_text(window, 0) == QStringLiteral("garden copy.psd*"));
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden copy.psd"));
  CHECK(same_picture(composite_of(MainWindowTestAccess::document(window)), garden_picture));
  CHECK(only_float_window(window) == float_window);

#ifdef Q_OS_WIN
  // The title bar's right-click itself. Windows sends the window WM_CONTEXTMENU for it;
  // on the caption that opens the document menu once the message has returned, and only
  // there, so the window icon keeps the system menu. On the real Windows platform
  // (PATCHY_UI_TEST_PLATFORM=windows) the message goes to the float's own window. Under
  // the offscreen platform the float has no native window, so the handler gets the
  // message with a hidden window of this test's to hit-test.
  {
    const bool native = QGuiApplication::platformName() == QStringLiteral("windows");
    HWND hwnd = native ? reinterpret_cast<HWND>(float_window->winId()) : nullptr;
    HWND scratch = nullptr;
    if (!native) {
      WNDCLASSW window_class{};
      window_class.lpfnWndProc = DefWindowProcW;
      window_class.hInstance = GetModuleHandleW(nullptr);
      window_class.lpszClassName = L"PatchyFloatMenuTestWindow";
      RegisterClassW(&window_class);  // a second registration fails harmlessly
      scratch = CreateWindowExW(0, window_class.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 200, 200, 480, 320,
                                nullptr, nullptr, window_class.hInstance, nullptr);
      hwnd = scratch;
    }
    const auto destroy_scratch = qScopeGuard([scratch] {
      if (scratch != nullptr) {
        DestroyWindow(scratch);
      }
    });
    CHECK(hwnd != nullptr);
    RECT frame{};
    CHECK(hwnd != nullptr && GetWindowRect(hwnd, &frame) != FALSE);
    const QPoint offset(160, 16);  // on the caption, in physical pixels from the frame's corner
    const auto at = [&frame](int x, int y) {
      return MAKELPARAM(static_cast<WORD>(frame.left + x), static_cast<WORD>(frame.top + y));
    };
    const auto caption = at(offset.x(), offset.y());
    CHECK(SendMessageW(hwnd, WM_NCHITTEST, 0, caption) == HTCAPTION);
    MainWindowTestAccess::activate_session(window, 1);  // the copy, a tab
    QApplication::processEvents();
    CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden copy.psd"));

    // Not the title bar's: the client area, the keyboard's context menu, the icon, the
    // left button.
    qintptr result = 1;
    const POINT origin{frame.left, frame.top};
    MSG client{hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), at(160, 200), 0, origin};
    CHECK(!float_window->handle_native_message(&client, &result));
    MSG keyboard{hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), static_cast<LPARAM>(-1), 0, origin};
    CHECK(!float_window->handle_native_message(&keyboard, &result));
    MSG icon_up{hwnd, WM_NCRBUTTONUP, HTSYSMENU, caption, 0, origin};
    CHECK(!float_window->handle_native_message(&icon_up, &result));
    MSG left_up{hwnd, WM_NCLBUTTONUP, HTCAPTION, caption, 0, origin};
    CHECK(!float_window->handle_native_message(&left_up, &result));
    CHECK(result == 1);

    TabMenuEntry title_bar_menu;
    QImage window_image;
    QTimer driver;
    driver.setInterval(10);
    QObject::connect(&driver, &QTimer::timeout, [&] {
      for (auto* widget : QApplication::topLevelWidgets()) {
        auto* menu = qobject_cast<QMenu*>(widget);
        if (native && window_image.isNull() && menu != nullptr &&
            menu->objectName() == QStringLiteral("documentFloatContextMenu") && menu->isVisible()) {
          window_image = native_window_image(hwnd);
        }
      }
      if (drive_document_menu(window, QStringLiteral("documentFloatContextMenu"),
                              QStringLiteral("documentTabDuplicateAction"), false,
                              native ? std::string() : std::string("float_document_menu"), title_bar_menu)) {
        driver.stop();
      }
    });
    const auto wait_for_menu = [&] {
      QElapsedTimer waited;
      waited.start();
      while (!title_bar_menu.menu_seen && waited.elapsed() < 5000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
      }
      driver.stop();
    };
    driver.start();
    if (native) {
      CHECK(PostMessageW(hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), caption) != FALSE);
    } else {
      // Both messages a click may bring, one after the other: both are taken, one menu opens.
      MSG button_up{hwnd, WM_NCRBUTTONUP, HTCAPTION, caption, 0, origin};
      CHECK(float_window->handle_native_message(&button_up, &result));
      CHECK(result == 0);
      MSG context{hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), caption, 0, origin};
      CHECK(float_window->handle_native_message(&context, &result));
    }
    wait_for_menu();
    CHECK(title_bar_menu.menu_seen);
    if (!native) {
      TabMenuEntry second;
      QApplication::processEvents();
      CHECK(!drive_document_menu(window, QStringLiteral("documentFloatContextMenu"), QString(), false, {}, second));
      // A later click opens it again.
      QTest::qWait(300);
      title_bar_menu = TabMenuEntry{};
      driver.start();
      MSG context{hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), caption, 0, origin};
      CHECK(float_window->handle_native_message(&context, &result));
      wait_for_menu();
      CHECK(title_bar_menu.menu_seen);
    }
    CHECK(title_bar_menu.order == expected_order);
    CHECK(title_bar_menu.active_title == QStringLiteral("garden.psd"));
    if (native && title_bar_menu.menu_seen) {
      // The menu opens where the title bar was clicked.
      const auto ratio = float_window->devicePixelRatioF();
      const auto expected_position = float_window->frameGeometry().topLeft() +
                                     QPoint(qRound(offset.x() / ratio), qRound(offset.y() / ratio));
      const auto delta = title_bar_menu.menu_position - expected_position;
      if (std::abs(delta.x()) > 3 || std::abs(delta.y()) > 3) {
        std::cerr << "title bar menu at " << title_bar_menu.menu_position.x() << ',' << title_bar_menu.menu_position.y()
                  << " expected " << expected_position.x() << ',' << expected_position.y() << '\n';
      }
      CHECK(std::abs(delta.x()) <= 3 && std::abs(delta.y()) <= 3);
      // Review capture for the desk card: the float as the system draws it, with the menu
      // where it opened (both are Patchy's own windows).
      if (!window_image.isNull() && !title_bar_menu.menu_image.isNull()) {
        QImage composed(std::max(window_image.width(), offset.x() + title_bar_menu.menu_image.width() + 8),
                        std::max(window_image.height(), offset.y() + title_bar_menu.menu_image.height() + 8),
                        QImage::Format_ARGB32_Premultiplied);
        composed.fill(Qt::transparent);
        {
          QPainter painter(&composed);
          painter.drawImage(QPoint(0, 0), window_image);
          painter.drawImage(offset, title_bar_menu.menu_image);
        }
        std::filesystem::create_directories("test-artifacts");
        CHECK(composed.save(QStringLiteral("test-artifacts/float_document_menu_on_title_bar.png")));
      }

      // A native popup menu of this thread, closed as soon as it is seen: the system menu.
      const auto system_menu_opens_after = [&](const std::function<void()>& post) {
        bool seen = false;
        int ticks = 0;
        QTimer watch;
        watch.setInterval(50);
        QObject::connect(&watch, &QTimer::timeout, [&] {
          ++ticks;
          HWND popup = nullptr;
          while ((popup = FindWindowExW(nullptr, popup, L"#32768", nullptr)) != nullptr) {
            if (GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() && IsWindowVisible(popup) != FALSE) {
              seen = true;
            }
          }
          if (seen || ticks > 30) {
            EndMenu();
            if (GetCapture() != nullptr) {
              ReleaseCapture();
            }
            watch.stop();
          }
        });
        watch.start();
        post();
        QElapsedTimer waited;
        waited.start();
        while (watch.isActive() && waited.elapsed() < 4000) {
          QApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        watch.stop();
        return seen;
      };
      // The window icon keeps the system menu.
      LPARAM icon = 0;
      for (int x = 10; x <= 40 && icon == 0; x += 2) {
        if (SendMessageW(hwnd, WM_NCHITTEST, 0, at(x, 18)) == HTSYSMENU) {
          icon = at(x, 18);
        }
      }
      CHECK(icon != 0);
      const bool icon_menu = icon != 0 && system_menu_opens_after([&] {
        PostMessageW(hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), icon);
      });
      CHECK(icon_menu);
      // Told only: the button messages of a right-click on the caption, as far as posted
      // messages can stand in for the mouse. The document menu, not the system menu, should
      // follow. Not a check: only a real click shows what Windows sends.
      title_bar_menu = TabMenuEntry{};
      driver.start();
      RECT client_rect{};
      POINT client_origin{0, 0};
      GetClientRect(hwnd, &client_rect);
      ClientToScreen(hwnd, &client_origin);
      const auto client_point = MAKELPARAM(static_cast<WORD>(frame.left + offset.x() - client_origin.x),
                                           static_cast<WORD>(frame.top + offset.y() - client_origin.y));
      const bool system_menu_after_buttons = system_menu_opens_after([&] {
        PostMessageW(hwnd, WM_NCRBUTTONDOWN, HTCAPTION, caption);
        PostMessageW(hwnd, WM_RBUTTONUP, 0, client_point);
      });
      wait_for_menu();
      std::cout << "  native title bar: document menu on the caption yes, system menu on the icon "
                << (icon_menu ? "yes" : "no") << "; posted button messages: document menu "
                << (title_bar_menu.menu_seen ? "yes" : "no") << ", system menu "
                << (system_menu_after_buttons ? "yes" : "no") << '\n';
    }
  }
#endif

  // Dock to Tabs puts the float's document back among the tabs, where its menu offers
  // Float in Window again.
  CHECK(use_float_menu_entry(window, *float_window, QStringLiteral("documentTabDockAction"), true).enabled);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(only_float_window(window) == nullptr);
  CHECK(tabs->count() == 2);
  int garden_tab = -1;
  for (int index = 0; index < tabs->count(); ++index) {
    if (tab_text(window, index) == QStringLiteral("garden.psd")) {
      garden_tab = index;
    }
  }
  CHECK(garden_tab >= 0);
  if (garden_tab < 0) {
    return;
  }
  const auto docked_menu = use_tab_menu_entry(window, garden_tab, QStringLiteral("documentTabFloatAction"), false);
  CHECK(docked_menu.present && docked_menu.order == tab_menu.order);

  // Close on a float's menu closes that document, not the active one.
  activate_tab(window, garden_tab);
  MainWindowTestAccess::float_active_document(window);
  QApplication::processEvents();
  float_window = only_float_window(window);
  CHECK(float_window != nullptr);
  if (float_window == nullptr) {
    return;
  }
  MainWindowTestAccess::activate_session(window, 1);
  QApplication::processEvents();
  CHECK(use_float_menu_entry(window, *float_window, QStringLiteral("documentTabCloseAction"), true).enabled);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::session_count(window) == 1);
  CHECK(only_float_window(window) == nullptr);
  CHECK(MainWindowTestAccess::active_session_title(window) == QStringLiteral("garden copy.psd"));
}

}  // namespace

std::vector<patchy::test::TestCase> document_rename_tests() {
  return {
      {"ui_document_tab_rename_file_updates_path_title_recent_and_recovery",
       ui_document_tab_rename_file_updates_path_title_recent_and_recovery},
      {"ui_document_tab_rename_file_refuses_existing_target", ui_document_tab_rename_file_refuses_existing_target},
      {"ui_document_tab_rename_file_changes_case_only", ui_document_tab_rename_file_changes_case_only},
      {"ui_document_tab_rename_file_rejects_invalid_names", ui_document_tab_rename_file_rejects_invalid_names},
      {"ui_document_tab_rename_file_disabled_without_a_file", ui_document_tab_rename_file_disabled_without_a_file},
      {"ui_document_tab_rename_file_handles_unicode_paths", ui_document_tab_rename_file_handles_unicode_paths},
      {"ui_document_tab_rename_file_review_captures", ui_document_tab_rename_file_review_captures},
      {"ui_document_tab_path_tooltip_tells_same_names_apart", ui_document_tab_path_tooltip_tells_same_names_apart},
      {"ui_document_tab_path_tooltip_review_captures", ui_document_tab_path_tooltip_review_captures},
      {"ui_document_tab_duplicate_document_is_independent", ui_document_tab_duplicate_document_is_independent},
      {"ui_document_tab_copy_image_to_clipboard_copies_the_clicked_document",
       ui_document_tab_copy_image_to_clipboard_copies_the_clicked_document},
      {"ui_document_tab_duplicate_review_captures", ui_document_tab_duplicate_review_captures},
      {"ui_float_window_document_menu_matches_the_tab_menu", ui_float_window_document_menu_matches_the_tab_menu},
  };
}
