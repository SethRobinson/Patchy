// Preferences > Application > Remember recent files and folders (GitHub issue 877,
// docs/ui-conventions-menus-recent-list.md "Turning recent files off"). Off keeps no recent
// files, folders or Home Screen pictures anywhere, deletes the ones there are, and reaches
// every Patchy that shares the history, whatever settings it runs with.

#include "app_shell_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include "ui/app_settings.hpp"
#include "ui/background_workers.hpp"
#include "ui/main_window.hpp"
#include "ui/recent_file_list.hpp"
#include "ui/recent_history.hpp"
#include "ui/recent_thumbnails.hpp"
#include "ui/start_panel.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QImage>
#include <QLinearGradient>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QSettings>
#include <QStringList>
#include <QTabWidget>
#include <QTimer>
#include <QVariant>

#include <algorithm>
#include <chrono>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::app_shell_support::run_preferences_dialog;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::StartPanel;

const auto kFiles = QStringLiteral("recentFiles");
const auto kFolders = QStringLiteral("recentFolders");
const auto kRemember = QStringLiteral("rememberRecentFiles");

// Points an environment variable at an ASCII test folder or file for the scope.
class PathVariable {
 public:
  PathVariable(const char* name, const QString& value)
      : name_(name), had_(qEnvironmentVariableIsSet(name)), old_(qgetenv(name)) {
    qputenv(name, value.toUtf8());
  }
  ~PathVariable() {
    if (had_) {
      qputenv(name_, old_);
    } else {
      qunsetenv(name_);
    }
  }
  PathVariable(const PathVariable&) = delete;
  PathVariable& operator=(const PathVariable&) = delete;

 private:
  const char* name_;
  bool had_;
  QByteArray old_;
};

// A history file and a picture folder of the test's own, as the MCP connector's runs have the
// user's: the history is one file, the window's other settings are another. Everything a test
// writes is under test-artifacts/recent-history-option/<leaf>.
struct HistoryStore {
  static QString fresh_folder(const QString& leaf) {
    ensure_artifact_dir();
    const auto dir = QStringLiteral("test-artifacts/recent-history-option/") + leaf;
    remove_test_scratch_dir(dir);
    CHECK(QDir().mkpath(dir));
    return QFileInfo(dir).absoluteFilePath();
  }

  explicit HistoryStore(const QString& leaf)
      : folder(fresh_folder(leaf)),
        ini(folder + QStringLiteral("/history.ini")),
        pictures(folder + QStringLiteral("/pictures")),
        ini_variable("PATCHY_RECENT_SETTINGS_FILE", ini),
        pictures_variable("PATCHY_RECENT_THUMBNAILS_DIR", pictures) {
    patchy::ui::set_stored_start_panel_recent_grid_view(true);
    patchy::ui::app_settings().sync();
  }

  // The history file's own value; invalid when the key is not there at all.
  [[nodiscard]] QVariant stored(const QString& key) const {
    QSettings settings(ini, QSettings::IniFormat);
    settings.sync();
    return settings.value(key);
  }
  [[nodiscard]] QStringList files() const { return stored(kFiles).toStringList(); }
  [[nodiscard]] QStringList folders() const { return stored(kFolders).toStringList(); }
  // No list is stored at all, not even an empty one.
  [[nodiscard]] bool has_no_lists() const { return !stored(kFiles).isValid() && !stored(kFolders).isValid(); }
  void write(const QStringList& files, const QStringList& folders) const {
    QSettings settings(ini, QSettings::IniFormat);
    settings.setValue(kFiles, files);
    settings.setValue(kFolders, folders);
    settings.sync();
  }
  // Pictures and "no picture" markers in the cache folder.
  [[nodiscard]] int picture_count() const {
    return static_cast<int>(
        QDir(pictures).entryList({QStringLiteral("*.png"), QStringLiteral("*.none")}, QDir::Files).size());
  }

  QString folder;
  QString ini;
  QString pictures;
  PathVariable ini_variable;
  PathVariable pictures_variable;
  SettingsValueRestorer grid{QStringLiteral("startPanel/recentFilesGridView")};
  SettingsValueRestorer keep{QStringLiteral("startPanel/keepThumbnailsInListView")};
  SettingsValueRestorer network{QStringLiteral("startPanel/networkThumbnails")};
  SettingsValueRestorer open_dir{QStringLiteral("lastOpenDirectory")};
  SettingsValueRestorer save_dir{QStringLiteral("lastSaveDirectory")};
};

QString write_picture(const QString& path, QColor top, QColor bottom, QSize size = QSize(480, 320)) {
  QImage image(size, QImage::Format_RGB32);
  QPainter painter(&image);
  QLinearGradient sky(0, 0, 0, size.height());
  sky.setColorAt(0.0, top);
  sky.setColorAt(1.0, bottom);
  painter.fillRect(image.rect(), sky);
  painter.end();
  CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
  CHECK(image.save(path, "PNG"));
  return path;
}

StartPanel& start_panel(MainWindow& window) {
  auto* panel = window.findChild<StartPanel*>(QStringLiteral("startPanel"));
  CHECK(panel != nullptr);
  return *panel;
}

bool pictures_idle(MainWindow& window) {
  return process_events_until([&] { return !start_panel(window).recent_thumbnails().busy(); }, 8000);
}

QWidget& recent_section(MainWindow& window) {
  auto* section = window.findChild<QWidget*>(QStringLiteral("startPanelRecentSection"));
  CHECK(section != nullptr);
  return *section;
}

QMenu& recent_menu(MainWindow& window, bool folders) {
  auto* menu = window.findChild<QMenu*>(folders ? QStringLiteral("fileOpenRecentFolderMenu")
                                                : QStringLiteral("fileOpenRecentMenu"));
  CHECK(menu != nullptr);
  return *menu;
}

// What opening the File menu does: every window rereads the shared history then.
void open_file_menu(MainWindow& window) {
  auto* file_menu = qobject_cast<QMenu*>(recent_menu(window, false).parentWidget());
  CHECK(file_menu != nullptr);
  CHECK(QMetaObject::invokeMethod(file_menu, "aboutToShow", Qt::DirectConnection));
}

bool menus_are_empty(MainWindow& window) {
  bool empty = true;
  for (const bool folders : {false, true}) {
    auto& menu = recent_menu(window, folders);
    empty = empty && !menu.isEnabled() && menu.actions().isEmpty() && recent_menu_paths(menu).isEmpty();
  }
  return empty;
}

// Whether Search Commands offers a row named `name`.
bool search_offers(MainWindow& window, const QString& name) {
  require_action(window, "helpSearchCommandsAction")->trigger();
  QApplication::processEvents();
  QPointer<QFrame> popup = window.findChild<QFrame*>(QStringLiteral("commandSearchPopup"));
  CHECK(popup != nullptr);
  auto* edit = popup->findChild<QLineEdit*>(QStringLiteral("commandSearchEdit"));
  auto* list = popup->findChild<QListWidget*>(QStringLiteral("commandSearchList"));
  CHECK(edit != nullptr && list != nullptr);
  edit->setText(name);
  QApplication::processEvents();
  bool found = false;
  for (int row = 0; row < list->count(); ++row) {
    found = found || list->item(row)->text() == name;
  }
  popup->close();
  QApplication::processEvents();
  return found;
}

// Whether Patchy's own save window has the list of recent names.
bool save_window_lists_recent_files(MainWindow& window) {
  bool saw_dialog = false;
  bool has_list = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    has_list = dialog->findChild<QComboBox*>(QStringLiteral("saveAsRecentFileNameCombo")) != nullptr;
    saw_dialog = true;
    dialog->reject();
  }));
  require_action(window, "fileSaveAsAction")->trigger();
  CHECK(saw_dialog);
  return has_list;
}

void close_every_document(MainWindow& window) {
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  for (int guard = 0; guard < 16 && tabs->count() > 0; ++guard) {
    CHECK(MainWindowTestAccess::close_document_tab(window, tabs->currentIndex()));
    QApplication::processEvents();
  }
  CHECK(tabs->count() == 0);
}

QCheckBox& check_box(QDialog& dialog, const char* name) {
  auto* check = dialog.findChild<QCheckBox*>(QLatin1String(name));
  CHECK(check != nullptr);
  return *check;
}

// The whole option through Preferences: on by default, Cancel changes nothing, OK with it off
// deletes the lists and the pictures and empties every place that shows them, nothing is
// recorded while it is off, and on again starts empty and records.
void ui_preferences_remember_recent_files_off_and_on() {
  HistoryStore store(QStringLiteral("preference"));
  patchy::ui::set_stored_start_panel_keep_thumbnails_in_list_view(true);
  patchy::ui::set_stored_start_panel_network_thumbnails(true);
  const auto photos = store.folder + QStringLiteral("/Photos");
  const auto drafts = store.folder + QStringLiteral("/Drafts");
  const auto harbor = write_picture(photos + QStringLiteral("/harbor.png"), QColor(66, 135, 206), QColor(238, 196, 132));
  const auto forest = write_picture(photos + QStringLiteral("/forest.png"), QColor(150, 196, 140), QColor(28, 82, 54));
  const auto poster = write_picture(drafts + QStringLiteral("/poster.png"), QColor(232, 96, 82), QColor(92, 44, 110));
  const QStringList files{harbor, forest, poster};
  const QStringList folders{photos, drafts};
  store.write(files, folders);
  CHECK(patchy::ui::stored_remember_recent_files());  // on without a key
  CHECK(!store.stored(kRemember).isValid());

  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto& panel = start_panel(window);
  auto& section = recent_section(window);
  CHECK(section.isVisible());
  CHECK(process_events_until([&] { return store.picture_count() == 3; }, 8000));
  CHECK(pictures_idle(window));
  QApplication::processEvents();
  save_widget_artifact("home_screen_recent_files_on", window);
  CHECK(recent_menu_paths(recent_menu(window, false)) == files);
  CHECK(recent_menu_paths(recent_menu(window, true)) == folders);
  CHECK(search_offers(window, QStringLiteral("harbor.png")));

  // Cancel leaves everything as it was.
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    check_box(dialog, "preferencesRememberRecentFilesCheck").setChecked(false);
  });
  CHECK(patchy::ui::stored_remember_recent_files());
  CHECK(store.files() == files);
  CHECK(store.folders() == folders);
  CHECK(section.isVisible());
  CHECK(pictures_idle(window));
  CHECK(store.picture_count() == 3);

  // OK for something else does not touch the lists either.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto& remember = check_box(dialog, "preferencesRememberRecentFilesCheck");
    auto& keep = check_box(dialog, "preferencesKeepRecentThumbnailsInListCheck");
    auto& network = check_box(dialog, "preferencesNetworkRecentThumbnailsCheck");
    CHECK(remember.isChecked());
    CHECK(remember.text() == QStringLiteral("Remember recent files and folders"));
    CHECK(remember.toolTip().contains(QStringLiteral("deletes the current lists")));
    CHECK(remember.toolTip().contains(QStringLiteral("files themselves are not touched")));
    CHECK(keep.isEnabled() && network.isEnabled());
    // The two rows about its thumbnails follow it, right below.
    CHECK(select_preferences_page(dialog, QStringLiteral("Application")));
    dialog.resize(std::max(dialog.width(), 900), std::max(dialog.height(), 640));
    for (auto* parent = remember.parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(&remember, 50, 200);
        break;
      }
    }
    QApplication::processEvents();
    CHECK(remember.isVisible());
    const auto top = [&dialog](QWidget& widget) { return widget.mapTo(&dialog, QPoint(0, 0)).y(); };
    CHECK(top(remember) < top(keep) && top(keep) < top(network));
    save_widget_artifact("preferences_remember_recent_files", dialog);
  });
  CHECK(!store.stored(kRemember).isValid());
  CHECK(store.files() == files);
  CHECK(store.picture_count() == 3);

  // Off, with "keep the thumbnails" on and the grid showing: neither saves the pictures.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    check_box(dialog, "preferencesRememberRecentFilesCheck").setChecked(false);
    CHECK(!check_box(dialog, "preferencesKeepRecentThumbnailsInListCheck").isEnabled());
    CHECK(!check_box(dialog, "preferencesNetworkRecentThumbnailsCheck").isEnabled());
  });
  CHECK(!patchy::ui::stored_remember_recent_files());
  CHECK(store.stored(kRemember).toString() == QStringLiteral("false"));
  CHECK(store.has_no_lists());
  CHECK(patchy::ui::stored_start_panel_keep_thumbnails_in_list_view());  // the two choices stay
  CHECK(patchy::ui::stored_start_panel_network_thumbnails());
  CHECK(!section.isVisible());
  for (const auto* name : {"startPanelRecentLabel", "startPanelRecentClearButton", "startPanelRecentFilterEdit",
                           "startPanelRecentSortButton", "startPanelRecentSortDirectionButton",
                           "startPanelRecentListViewButton", "startPanelRecentGridViewButton", "startPanelRecentList"}) {
    auto* control = window.findChild<QWidget*>(QLatin1String(name));
    CHECK(control != nullptr && !control->isVisible());
  }
  CHECK(menus_are_empty(window));
  CHECK(pictures_idle(window));
  CHECK(store.picture_count() == 0);
  for (const auto& path : files) {
    CHECK(QFileInfo::exists(path));  // the files themselves stay
  }
  CHECK(!search_offers(window, QStringLiteral("harbor.png")));
  QApplication::processEvents();
  save_widget_artifact("home_screen_recent_files_off", window);

  // Nothing is recorded, whatever records while it is on: an open, a save under a new name, a
  // flat copy, a renamed file, a folder; no picture, no check of the entries, no picture read.
  const int requests = panel.recent_thumbnails().requests_made();
  MainWindowTestAccess::open_document_path_as_user(window, harbor);
  CHECK(MainWindowTestAccess::active_session_path(window) == harbor);
  CHECK(!MainWindowTestAccess::start_recent_history_check(window));
  CHECK(!save_window_lists_recent_files(window));
  const auto saved = drafts + QStringLiteral("/harbor.psd");
  CHECK(MainWindowTestAccess::save_document_to_path(window, saved));
  MainWindowTestAccess::add_recent_file(window, poster);
  MainWindowTestAccess::replace_recent_file(window, saved, drafts + QStringLiteral("/renamed.psd"));
  CHECK(MainWindowTestAccess::open_folder_path(window, photos) > 0);
  open_file_menu(window);
  CHECK(menus_are_empty(window));
  process_events_for(1900);  // past the last retry of a picture taken from the canvas
  CHECK(pictures_idle(window));
  close_every_document(window);
  CHECK(panel.isVisible() && !section.isVisible());
  CHECK(pictures_idle(window));
  CHECK(store.has_no_lists());
  CHECK(store.picture_count() == 0);
  CHECK(panel.recent_thumbnails().requests_made() == requests);

  // On again: empty, no key, and the next open is recorded with its folder and picture.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto& remember = check_box(dialog, "preferencesRememberRecentFilesCheck");
    CHECK(!remember.isChecked());
    CHECK(!check_box(dialog, "preferencesKeepRecentThumbnailsInListCheck").isEnabled());
    CHECK(check_box(dialog, "preferencesKeepRecentThumbnailsInListCheck").isChecked());
    remember.setChecked(true);
    CHECK(check_box(dialog, "preferencesKeepRecentThumbnailsInListCheck").isEnabled());
    CHECK(check_box(dialog, "preferencesNetworkRecentThumbnailsCheck").isEnabled());
  });
  CHECK(patchy::ui::stored_remember_recent_files());
  CHECK(!store.stored(kRemember).isValid());
  CHECK(store.has_no_lists());
  CHECK(!section.isVisible());
  CHECK(menus_are_empty(window));
  MainWindowTestAccess::open_document_path_as_user(window, forest);
  CHECK(store.files() == QStringList{forest});
  CHECK(store.folders() == QStringList{photos});
  CHECK(recent_menu_paths(recent_menu(window, false)) == QStringList{forest});
  CHECK(save_window_lists_recent_files(window));
  CHECK(MainWindowTestAccess::start_recent_history_check(window));
  close_every_document(window);
  CHECK(section.isVisible());
  CHECK(process_events_until([&] { return store.picture_count() == 1; }, 8000));
  CHECK(pictures_idle(window));
}

// The option is stored with the shared history, not with a window's own settings: an isolated
// run (the MCP connector, a script) and a window that was already open obey a change made by
// another Patchy, and the open window takes its own leftovers with it.
void ui_recent_files_off_reaches_every_patchy_sharing_the_history() {
  HistoryStore store(QStringLiteral("shared"));
  const auto photos = store.folder + QStringLiteral("/Photos");
  const auto harbor = write_picture(photos + QStringLiteral("/harbor.png"), QColor(66, 135, 206), QColor(238, 196, 132));
  const auto forest = write_picture(photos + QStringLiteral("/forest.png"), QColor(150, 196, 140), QColor(28, 82, 54));
  const auto orphan = store.pictures + QLatin1Char('/') + QString(40, QLatin1Char('b')) + QStringLiteral(".png");

  MainWindow window;
  show_window_empty(window);
  MainWindow worker;
  worker.set_cli_automation_mode(true);
  MainWindowTestAccess::open_document_path_as_user(window, harbor);
  CHECK(store.files() == QStringList{harbor});
  CHECK(process_events_until([&] { return store.picture_count() == 1; }, 8000));
  CHECK(pictures_idle(window));

  // Another Patchy turns it off and deletes the pictures.
  CHECK(patchy::ui::set_stored_remember_recent_files(false));
  CHECK(!patchy::ui::set_stored_remember_recent_files(false));  // already stored: no change
  CHECK(store.stored(kRemember).isValid());
  CHECK(!patchy::ui::app_settings().contains(kRemember));  // the window's own settings know nothing of it
  CHECK(store.has_no_lists());
  CHECK(QFile::remove(patchy::ui::recent_thumbnail_cache_file(harbor)));

  // The isolated run opens and saves without a trace.
  MainWindowTestAccess::open_document_path(worker, forest);
  CHECK(MainWindowTestAccess::save_document_to_path(worker, store.folder + QStringLiteral("/worker.psd")));
  CHECK(store.has_no_lists());
  bool update_ran = false;
  CHECK(patchy::ui::update_recent_history(kFiles, 10, [&](QStringList& paths) {
          update_ran = true;
          paths << forest;
        }).isEmpty());
  CHECK(!update_ran);

  // The open window has not looked at the history since. Closing its document would store that
  // document's picture; it finds the option off first, and lets go of everything.
  CHECK(recent_menu_paths(recent_menu(window, false)) == QStringList{harbor});
  close_every_document(window);
  CHECK(pictures_idle(window));
  CHECK(store.picture_count() == 0);
  CHECK(menus_are_empty(window));
  CHECK(!recent_section(window).isVisible());

  // On again elsewhere: the Home Screen's own refresh shows what is recorded from then on.
  CHECK(patchy::ui::set_stored_remember_recent_files(true));
  MainWindowTestAccess::open_document_path(worker, forest);
  CHECK(store.files() == QStringList{forest});
  CHECK(process_events_until([&] { return recent_section(window).isVisible(); }, 6000));
  CHECK(process_events_until([&] { return store.picture_count() == 1; }, 8000));
  CHECK(pictures_idle(window));

  // Off elsewhere once more, and this window quits before it looks again.
  CHECK(patchy::ui::set_stored_remember_recent_files(false));
  write_picture(orphan, Qt::red, Qt::blue, QSize(8, 8));
  CHECK(window.close());
  CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::seconds(8)));
  CHECK(store.picture_count() == 0);
  worker.set_cli_automation_mode(false);
}

// Work under way when the option goes off leaves nothing: pictures being made for the grid, a
// picture waiting for a document's first render, and a check of the stored entries.
void ui_recent_files_off_stops_work_in_flight() {
  HistoryStore store(QStringLiteral("in-flight"));
  const auto photos = store.folder + QStringLiteral("/Photos");
  QStringList files;
  for (int index = 0; index < 10; ++index) {
    files << write_picture(photos + QStringLiteral("/photo_%1.png").arg(index), QColor::fromHsv(index * 36, 160, 220),
                           QColor::fromHsv(index * 36, 200, 90), QSize(1800, 1200));
  }
  store.write(files, {photos});
  MainWindow window;
  show_window_empty(window);
  window.resize(1280, 860);
  auto& cache = start_panel(window).recent_thumbnails();
  // The cells have asked for their pictures and the worker is on them. The change comes from
  // another Patchy and is noticed right away: Preferences takes long enough to open that the
  // pictures could be finished.
  CHECK(process_events_until([&] { return cache.requests_made() > 0 && cache.busy(); }, 8000));
  CHECK(MainWindowTestAccess::start_recent_history_check(window));
  CHECK(patchy::ui::set_stored_remember_recent_files(false));
  open_file_menu(window);
  CHECK(process_events_until([&] { return !MainWindowTestAccess::recent_history_check_in_flight(window); }, 8000));
  CHECK(pictures_idle(window));
  process_events_for(300);
  CHECK(store.picture_count() == 0);
  CHECK(store.has_no_lists());
  CHECK(menus_are_empty(window));
  CHECK(!recent_section(window).isVisible());

  // A document opened with the option on and turned off before its picture is taken.
  CHECK(patchy::ui::set_stored_remember_recent_files(true));
  open_file_menu(window);
  MainWindowTestAccess::open_document_path_as_user(window, files.first());
  CHECK(store.files() == QStringList{files.first()});
  CHECK(patchy::ui::set_stored_remember_recent_files(false));
  process_events_for(1900);
  close_every_document(window);
  CHECK(pictures_idle(window));
  CHECK(store.picture_count() == 0);
  CHECK(store.has_no_lists());
}

// A start with the option already off: lists an older Patchy wrote are deleted at once, and
// the sweep after startup deletes the pictures left in the folder, in list view with "keep the
// thumbnails" on too. It touches only names the cache writes, and an unattended run sweeps
// nothing.
void ui_recent_files_off_sweeps_leftovers_after_a_start() {
  HistoryStore store(QStringLiteral("leftovers"));
  patchy::ui::set_stored_start_panel_recent_grid_view(false);
  patchy::ui::set_stored_start_panel_keep_thumbnails_in_list_view(true);
  CHECK(patchy::ui::set_stored_remember_recent_files(false));
  const auto photo =
      write_picture(store.folder + QStringLiteral("/photo.png"), QColor(66, 135, 206), QColor(238, 196, 132));
  write_picture(patchy::ui::recent_thumbnail_cache_file(photo), Qt::red, Qt::blue, QSize(8, 8));
  write_picture(store.pictures + QStringLiteral("/holiday.png"), Qt::red, Qt::blue, QSize(8, 8));
  {
    MainWindow window;
    window.set_cli_automation_mode(true);
    show_window_empty(window);
    process_events_for(patchy::ui::kRecentThumbnailSweepDelayMs + 500);
    CHECK(pictures_idle(window));
    CHECK(store.picture_count() == 2);
    window.set_cli_automation_mode(false);
  }
  store.write({photo}, {store.folder});
  MainWindow window;
  CHECK(store.has_no_lists());
  CHECK(store.stored(kRemember).isValid());
  show_window_empty(window);
  CHECK(!recent_section(window).isVisible());
  CHECK(menus_are_empty(window));
  CHECK(!MainWindowTestAccess::recent_history_check_in_flight(window));
  process_events_for(300);
  CHECK(store.picture_count() == 2);  // housekeeping, so never during startup
  CHECK(process_events_until([&] { return store.picture_count() == 1; }, patchy::ui::kRecentThumbnailSweepDelayMs + 6000));
  CHECK(QFileInfo::exists(store.pictures + QStringLiteral("/holiday.png")));
  CHECK(QFileInfo::exists(photo));
}

}  // namespace

std::vector<patchy::test::TestCase> recent_history_option_tests() {
  return {
      {"ui_preferences_remember_recent_files_off_and_on", ui_preferences_remember_recent_files_off_and_on},
      {"ui_recent_files_off_reaches_every_patchy_sharing_the_history",
       ui_recent_files_off_reaches_every_patchy_sharing_the_history},
      {"ui_recent_files_off_stops_work_in_flight", ui_recent_files_off_stops_work_in_flight},
      {"ui_recent_files_off_sweeps_leftovers_after_a_start", ui_recent_files_off_sweeps_leftovers_after_a_start},
  };
}
