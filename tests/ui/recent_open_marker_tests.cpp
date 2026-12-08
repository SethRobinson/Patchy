// File > Open Recent File and the Home Screen's Recent Files mark the files open in the window
// now (GitHub issue 787, docs/ui-conventions-menus.md "Recent files"): the row stays enabled,
// because choosing it switches to that document.

#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/recent_file_list.hpp"

#if defined(PATCHY_HAVE_QT_PDF)
#include "pdf_viewer_test_support.hpp"
#include "ui/pdf_viewer_window.hpp"
#endif

#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QListWidget>
#include <QMenu>
#include <QStatusBar>
#include <QString>
#include <QStringList>
#include <QTabWidget>

#include <iostream>
#include <vector>

using patchy::test::ui::ColorSchemeRestorer;
using patchy::test::ui::process_events_for;
using patchy::test::ui::process_events_until;
using patchy::test::ui::save_widget_artifact;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window_empty;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::RecentFileList;

namespace {

QString make_png(const QString& dir, const char* name, QColor color) {
  const auto path = dir + QLatin1Char('/') + QLatin1String(name);
  QImage image(64, 48, QImage::Format_RGB32);
  image.fill(color);
  CHECK(image.save(path));
  return path;
}

#if defined(PATCHY_HAVE_QT_PDF)
QString make_pdf(const QString& dir, const char* name) {
  const auto path = dir + QLatin1Char('/') + QLatin1String(name);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(patchy::test::ui::pdf_viewer_support::text_pdf_bytes({{"Meeting notes"}}));
  file.close();
  return path;
}
#endif

QString artifact_folder(const char* name) {
  patchy::test::ui::ensure_artifact_dir();
  const auto dir = QFileInfo(QStringLiteral("test-artifacts/") + QLatin1String(name)).absoluteFilePath();
  CHECK(QDir().mkpath(dir));
  return dir;
}

RecentFileList* open_recent_list(patchy::ui::MainWindow& window) {
  // RecentFileList has no Q_OBJECT, so findChild looks for the QListWidget.
  return dynamic_cast<RecentFileList*>(window.findChild<QListWidget*>(QStringLiteral("fileOpenRecentList")));
}

QListWidgetItem* row_of(QListWidget& list, const QString& path) {
  for (int row = 0; row < list.count(); ++row) {
    if (list.item(row)->data(patchy::ui::kRecentPathRole).toString() == path) {
      return list.item(row);
    }
  }
  return nullptr;
}

int tab_of(QTabWidget& tabs, const QString& file_name) {
  for (int index = 0; index < tabs.count(); ++index) {
    if (tabs.tabText(index).contains(file_name)) {
      return index;
    }
  }
  return -1;
}

// Two documents open, a third file closed: the menu marks the two open rows, every row stays
// enabled, a closed document's mark goes, and choosing a marked row switches to its tab
// instead of opening a second copy.
void ui_open_recent_marks_open_files() {
  SettingsValueRestorer recent_files(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders(QStringLiteral("recentFolders"));
  SettingsValueRestorer open_dir(QStringLiteral("lastOpenDirectory"));
  const auto dir = artifact_folder("recent_open_marks");
  const auto a = make_png(dir, "marks_a.png", QColor(70, 130, 180));
  const auto b = make_png(dir, "marks_b.png", QColor(200, 120, 40));
  const auto c = make_png(dir, "marks_c.png", QColor(60, 160, 90));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{a, b, c});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(tabs != nullptr && recent_menu != nullptr);
  if (tabs == nullptr || recent_menu == nullptr) {
    return;
  }

  MainWindowTestAccess::open_document_path_as_user(window, a);
  MainWindowTestAccess::open_document_path_as_user(window, b);
  CHECK(tabs->count() == 2);
  emit recent_menu->aboutToShow();
  QApplication::processEvents();
  auto* list = open_recent_list(window);
  CHECK(list != nullptr);
  if (list == nullptr) {
    return;
  }
  CHECK(list->is_open_path(a));
  CHECK(list->is_open_path(b));
  CHECK(!list->is_open_path(c));
  // Another spelling of the same path is the same file.
  CHECK(list->is_open_path(dir + QStringLiteral("/./marks_a.png")));
  for (const auto& path : {a, b, c}) {
    auto* item = row_of(*list, path);
    CHECK(item != nullptr && (item->flags() & Qt::ItemIsEnabled) != 0);
  }
  // The marker text comes from the catalog and is never empty.
  CHECK(!patchy::ui::recent_open_marker_text().isEmpty());

  // Closing a document takes its mark away the next time the menu shows.
  const auto a_tab = tab_of(*tabs, QStringLiteral("marks_a"));
  CHECK(a_tab >= 0);
  CHECK(MainWindowTestAccess::close_document_tab(window, a_tab));
  QApplication::processEvents();
  CHECK(tabs->count() == 1);
  emit recent_menu->aboutToShow();
  QApplication::processEvents();
  list = open_recent_list(window);
  CHECK(list != nullptr);
  if (list == nullptr) {
    return;
  }
  CHECK(!list->is_open_path(a));
  CHECK(list->is_open_path(b));

  // A marked row still works: it switches to that document (issue 560), no second copy.
  MainWindowTestAccess::open_document_path_as_user(window, c);
  CHECK(tabs->count() == 2);
  CHECK(tabs->currentIndex() == tab_of(*tabs, QStringLiteral("marks_c")));
  emit recent_menu->aboutToShow();
  QApplication::processEvents();
  list = open_recent_list(window);
  CHECK(list != nullptr);
  if (list == nullptr) {
    return;
  }
  auto* b_row = row_of(*list, b);
  CHECK(b_row != nullptr && list->is_open_path(b));
  if (b_row != nullptr) {
    emit list->itemClicked(b_row);
  }
  CHECK(process_events_until([&] { return tabs->currentIndex() == tab_of(*tabs, QStringLiteral("marks_b")); }));
  CHECK(tabs->count() == 2);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("marks_b.png")));

  // Everything closed: the Home Screen's list marks nothing.
  while (tabs->count() > 0) {
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
  }
  QApplication::processEvents();
  auto* home_list = dynamic_cast<RecentFileList*>(window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList")));
  CHECK(home_list != nullptr && home_list->isVisible());
  if (home_list != nullptr) {
    for (const auto& path : {a, b, c}) {
      CHECK(!home_list->is_open_path(path));
    }
  }
}

#if defined(PATCHY_HAVE_QT_PDF)
// The Home Screen stays up while a PDF is open in its viewer: that PDF's row is marked (a click
// brings the viewer forward), and the mark goes once the viewer closes.
void ui_home_screen_recent_marks_open_pdf_viewer() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  SettingsValueRestorer recent_files(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders(QStringLiteral("recentFolders"));
  SettingsValueRestorer open_dir(QStringLiteral("lastOpenDirectory"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const auto dir = artifact_folder("recent_open_marks_pdf");
  const auto pdf = make_pdf(dir, "marks_notes.pdf");
  const auto png = make_png(dir, "marks_photo.png", QColor(90, 90, 160));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{png, pdf});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* home_list = dynamic_cast<RecentFileList*>(window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList")));
  CHECK(home_list != nullptr);
  if (home_list == nullptr) {
    return;
  }
  CHECK(!home_list->is_open_path(pdf));
  MainWindowTestAccess::open_document_path_as_user(window, pdf);
  CHECK(window.findChildren<patchy::ui::PdfViewerWindow*>().size() == 1);
  QApplication::processEvents();
  CHECK(home_list->isVisible());
  CHECK(home_list->is_open_path(pdf));
  CHECK(!home_list->is_open_path(png));

  for (auto* viewer : window.findChildren<patchy::ui::PdfViewerWindow*>()) {
    viewer->close();
  }
  CHECK(process_events_until([&window] { return window.findChildren<patchy::ui::PdfViewerWindow*>().isEmpty(); }));
  // The Home Screen's refresh tick (every 2 s) takes the mark away.
  CHECK(process_events_until([home_list, &pdf] { return !home_list->is_open_path(pdf); }, 6000));
}
#endif

// Review captures for the desk card (GitHub issue 787): File > Open Recent File with two of
// four files open, in Dark and Light, and the Home Screen (list and grid) with a PDF open in
// its viewer. Uses only what main already had, so the same test takes the BEFORE shots.
void ui_open_recent_marks_issue_shots() {
  SettingsValueRestorer recent_files(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders(QStringLiteral("recentFolders"));
  SettingsValueRestorer open_dir(QStringLiteral("lastOpenDirectory"));
  SettingsValueRestorer grid_setting(QStringLiteral("startPanel/recentFilesGridView"));
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  const auto dir = artifact_folder("issue787");
  const auto beach = make_png(dir, "beach.png", QColor(70, 150, 200));
  const auto portrait = make_png(dir, "portrait.png", QColor(200, 130, 90));
  const auto logo = make_png(dir, "logo.png", QColor(60, 170, 100));
  const auto sketch = make_png(dir, "sketch.png", QColor(150, 150, 150));
  QStringList history{portrait, beach, logo, sketch};
#if defined(PATCHY_HAVE_QT_PDF)
  const auto notes = make_pdf(dir, "notes.pdf");
  history.insert(1, notes);
#endif

  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    const bool dark = scheme == patchy::ui::ColorSchemePreference::Dark;
    ColorSchemeRestorer restore_scheme(scheme);
    {
      auto settings = patchy::ui::app_settings();
      settings.setValue(QStringLiteral("recentFiles"), history);
      settings.sync();
    }
    patchy::ui::MainWindow window;
    show_window_empty(window);
    auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
    CHECK(recent_menu != nullptr);
    if (recent_menu == nullptr) {
      return;
    }
    MainWindowTestAccess::open_document_path_as_user(window, beach);
    MainWindowTestAccess::open_document_path_as_user(window, portrait);
    QApplication::processEvents();
    recent_menu->popup(window.mapToGlobal(QPoint(60, 60)));
    CHECK(process_events_until([recent_menu] { return recent_menu->isVisible(); }));
    process_events_for(100);
    save_widget_artifact(dark ? "issue787_open_recent_dark" : "issue787_open_recent_light", *recent_menu);
    recent_menu->close();
    QApplication::processEvents();
  }

#if defined(PATCHY_HAVE_QT_PDF)
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  for (const bool grid : {false, true}) {
    {
      auto settings = patchy::ui::app_settings();
      settings.setValue(QStringLiteral("recentFiles"), history);
      settings.setValue(QStringLiteral("startPanel/recentFilesGridView"), grid);
      settings.sync();
    }
    patchy::ui::MainWindow window;
    show_window_empty(window);
    window.resize(980, 640);
    auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
    CHECK(panel != nullptr);
    if (panel == nullptr) {
      return;
    }
    MainWindowTestAccess::open_document_path_as_user(window, notes);
    CHECK(window.findChildren<patchy::ui::PdfViewerWindow*>().size() == 1);
    CHECK(panel->isVisible());
    // Pictures arrive from the worker; give the grid time to fill.
    process_events_for(grid ? 2500 : 300);
    save_widget_artifact(grid ? "issue787_home_grid_dark" : "issue787_home_list_dark", *panel);
    for (auto* viewer : window.findChildren<patchy::ui::PdfViewerWindow*>()) {
      viewer->close();
    }
    CHECK(process_events_until([&window] { return window.findChildren<patchy::ui::PdfViewerWindow*>().isEmpty(); }));
  }
#endif
}

}  // namespace

std::vector<patchy::test::TestCase> recent_open_marker_tests() {
  return {
      {"ui_open_recent_marks_open_files", ui_open_recent_marks_open_files},
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_home_screen_recent_marks_open_pdf_viewer", ui_home_screen_recent_marks_open_pdf_viewer},
#endif
      {"ui_open_recent_marks_issue_shots", ui_open_recent_marks_issue_shots},
  };
}
