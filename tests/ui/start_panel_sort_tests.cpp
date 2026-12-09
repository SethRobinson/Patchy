// The Home Screen's Recent Files sort order (GitHub issue 793; docs/ui-conventions-menus-recent-list.md,
// "Sort order"): the orders themselves, the Sort menu and its direction button, the choice
// kept across restarts, sizes from the background check, the narrow layout, and the 500-entry
// list.

#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/network_mounts.hpp"
#include "ui/recent_file_list.hpp"
#include "ui/recent_file_sort.hpp"
#include "ui/start_panel.hpp"
#include "ui/theme_manager.hpp"
#include "ui/ui_text_size.hpp"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QLocale>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QScrollBar>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QToolButton>

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using patchy::test::ui::process_events_for;
using patchy::test::ui::process_events_until;
using patchy::test::ui::save_widget_artifact;
using patchy::test::ui::SettingsValueRestorer;
using patchy::ui::kRecentPathRole;
using patchy::ui::MainWindow;
using patchy::ui::RecentFileList;
using patchy::ui::RecentFileSortKey;
using patchy::ui::sorted_recent_paths;
using patchy::ui::StartPanel;

// The settings a test here changes, put back at the end of its scope.
struct SortTestSettings {
  SettingsValueRestorer recent{QStringLiteral("recentFiles")};
  SettingsValueRestorer folders{QStringLiteral("recentFolders")};
  SettingsValueRestorer grid{QStringLiteral("startPanel/recentFilesGridView")};
  SettingsValueRestorer key{QStringLiteral("startPanel/recentFilesSortKey")};
  SettingsValueRestorer reversed{QStringLiteral("startPanel/recentFilesSortReversed")};

  SortTestSettings() {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("startPanel/recentFilesSortKey"));
    settings.remove(QStringLiteral("startPanel/recentFilesSortReversed"));
    settings.setValue(QStringLiteral("startPanel/recentFilesGridView"), false);
    settings.sync();
  }
  void set_recent(const QStringList& paths) {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), paths);
    settings.sync();
  }
};

QString scratch_path(const QString& name) {
  patchy::test::ui::ensure_artifact_dir();
  const QDir dir(QStringLiteral("test-artifacts/start-panel-sort"));
  CHECK(QDir().mkpath(dir.absolutePath()));
  const auto path = QFileInfo(dir.filePath(name)).absoluteFilePath();
  CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
  return path;
}

// A file of `bytes` bytes (its content does not matter: only names and sizes are sorted).
QString write_sized(const QString& name, int bytes) {
  const auto path = scratch_path(name);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  CHECK(file.write(QByteArray(bytes, 'x')) == bytes);
  return path;
}

// The paths the rows show, in order (the no-match placeholder left out).
QStringList row_paths(QListWidget& list) {
  QStringList paths;
  for (int row = 0; row < list.count(); ++row) {
    if (const auto path = list.item(row)->data(kRecentPathRole).toString(); !path.isEmpty()) {
      paths << path;
    }
  }
  return paths;
}

QStringList pick(const QStringList& paths, const std::vector<int>& order) {
  QStringList picked;
  for (const int index : order) {
    picked << paths[index];
  }
  return picked;
}

void print_order(const char* what, const QStringList& paths) {
  std::cout << "[i793] " << what << ":";
  for (const auto& path : paths) {
    std::cout << ' ' << QFileInfo(path).fileName().toStdString();
  }
  std::cout << "\n";
}

struct SortParts {
  StartPanel* panel{nullptr};
  RecentFileList* list{nullptr};
  QLineEdit* filter{nullptr};
  QToolButton* sort{nullptr};
  QToolButton* direction{nullptr};
  QMenu* menu{nullptr};
};

SortParts sort_parts(QWidget& root) {
  SortParts parts;
  parts.panel = root.findChild<StartPanel*>(QStringLiteral("startPanel"));
  if (parts.panel == nullptr) {
    parts.panel = qobject_cast<StartPanel*>(&root);
  }
  parts.list = dynamic_cast<RecentFileList*>(root.findChild<QListWidget*>(QStringLiteral("startPanelRecentList")));
  parts.filter = root.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  parts.sort = root.findChild<QToolButton*>(QStringLiteral("startPanelRecentSortButton"));
  parts.direction = root.findChild<QToolButton*>(QStringLiteral("startPanelRecentSortDirectionButton"));
  parts.menu = root.findChild<QMenu*>(QStringLiteral("startPanelRecentSortMenu"));
  CHECK(parts.panel != nullptr && parts.list != nullptr && parts.filter != nullptr);
  CHECK(parts.sort != nullptr && parts.direction != nullptr && parts.menu != nullptr);
  return parts;
}

QAction* sort_action(SortParts& parts, const char* name) {
  auto* action = parts.menu->findChild<QAction*>(QLatin1String(name));
  CHECK(action != nullptr);
  return action;
}

// --- The orders ---------------------------------------------------------------------------

void ui_recent_file_sort_orders_keys_directions_and_ties() {
  using patchy::ui::recent_file_sort_key_from_token;
  using patchy::ui::recent_file_sort_key_token;
  // Newest first, as stored. Two files share a name in different folders (and in different
  // case), two share a size.
  const QStringList newest_first{
      QStringLiteral("C:/work/Beta.psd"),          // 0
      QStringLiteral("C:/work/alpha10.png"),       // 1
      QStringLiteral("C:/work/alpha2.png"),        // 2
      QStringLiteral("C:/work/gamma.jpg"),         // 3
      QStringLiteral("C:/work/other/ALPHA2.png"),  // 4
      QStringLiteral("C:/work/readme"),            // 5: no extension
  };
  const auto check = [&](RecentFileSortKey key, bool reversed, const std::vector<int>& order,
                         const QHash<QString, qint64>& sizes = {}) {
    const auto sorted = sorted_recent_paths(newest_first, key, reversed, sizes);
    const auto expected = pick(newest_first, order);
    if (sorted != expected) {
      print_order("got", sorted);
      print_order("expected", expected);
    }
    CHECK(sorted == expected);
  };
  // Recent: as stored, or oldest first.
  check(RecentFileSortKey::Recent, false, {0, 1, 2, 3, 4, 5});
  check(RecentFileSortKey::Recent, true, {5, 4, 3, 2, 1, 0});
  // Name: natural order ("alpha2" before "alpha10") without case; the two "alpha2" files keep
  // their newest-first order in both directions.
  check(RecentFileSortKey::Name, false, {2, 4, 1, 0, 3, 5});
  check(RecentFileSortKey::Name, true, {5, 3, 0, 1, 2, 4});
  // Type: the extension (none first), then the name; one flat list, no section per type.
  check(RecentFileSortKey::Type, false, {5, 3, 2, 4, 1, 0});
  check(RecentFileSortKey::Type, true, {0, 1, 2, 4, 3, 5});
  // File size: largest first; equal sizes newest first; unknown sizes last in both directions,
  // newest first (here 0 and 5: not reached yet, or a network file).
  const QHash<QString, qint64> sizes{{newest_first[1], 4000}, {newest_first[2], 100}, {newest_first[3], 4000},
                                     {newest_first[4], 700}};
  check(RecentFileSortKey::FileSize, false, {1, 3, 4, 2, 0, 5}, sizes);
  check(RecentFileSortKey::FileSize, true, {2, 4, 1, 3, 0, 5}, sizes);
  // No sizes at all: the stored order.
  check(RecentFileSortKey::FileSize, false, {0, 1, 2, 3, 4, 5});
  CHECK(sorted_recent_paths({}, RecentFileSortKey::Name, false).isEmpty());

  // The stored tokens, and what an unknown one means.
  for (const auto key : {RecentFileSortKey::Recent, RecentFileSortKey::Name, RecentFileSortKey::Type,
                         RecentFileSortKey::FileSize}) {
    CHECK(recent_file_sort_key_from_token(recent_file_sort_key_token(key)) == key);
  }
  CHECK(recent_file_sort_key_token(RecentFileSortKey::FileSize) == QStringLiteral("size"));
  CHECK(recent_file_sort_key_token(RecentFileSortKey::Recent) == QStringLiteral("recent"));
  CHECK(!recent_file_sort_key_from_token(QStringLiteral("dimensions")).has_value());
  CHECK(!recent_file_sort_key_from_token(QString()).has_value());
}

// --- The menu, the direction button and the stored choice ---------------------------------

void ui_start_panel_recent_sort_menu_orders_and_persists() {
  SortTestSettings settings;
  SettingsValueRestorer restore_geometry(QStringLiteral("window/normalGeometry"));
  // Newest first. Sizes differ so the order by size is known.
  const QStringList recent{write_sized(QStringLiteral("Beta.psd"), 500), write_sized(QStringLiteral("alpha10.png"), 4000),
                           write_sized(QStringLiteral("alpha2.png"), 100), write_sized(QStringLiteral("gamma.jpg"), 3000),
                           write_sized(QStringLiteral("other/ALPHA2.png"), 700)};
  settings.set_recent(recent);
  {
    MainWindow window;
    patchy::test::ui::show_window_empty(window);
    window.resize(1280, 860);
    auto parts = sort_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 5; }));
    // A profile that never chose: newest first, the button saying so.
    CHECK(parts.panel->recent_sort_key() == RecentFileSortKey::Recent && !parts.panel->recent_sort_reversed());
    CHECK(row_paths(*parts.list) == recent);
    CHECK(parts.sort->isVisible() && parts.direction->isVisible());
    CHECK(parts.sort->text().startsWith(QStringLiteral("Sort: Recent")));
    CHECK(parts.sort->menu() == parts.menu);
    CHECK(parts.sort->popupMode() == QToolButton::InstantPopup);
    CHECK(parts.direction->toolTip().startsWith(QStringLiteral("Newest first")));
    CHECK(!parts.direction->accessibleName().isEmpty() && !parts.sort->accessibleName().isEmpty());
    CHECK(parts.panel->sort_beside_filter());
    // Beside the filter, before List and Grid, on the header's line.
    auto* list_button = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentListViewButton"));
    CHECK(list_button != nullptr);
    const auto sort_at = parts.sort->mapTo(parts.panel, QPoint(0, 0));
    const auto filter_at = parts.filter->mapTo(parts.panel, QPoint(0, 0));
    const auto list_at = list_button->mapTo(parts.panel, QPoint(0, 0));
    CHECK(sort_at.x() > filter_at.x() + parts.filter->width() - 1 && sort_at.x() < list_at.x());
    CHECK(std::abs((sort_at.y() + parts.sort->height() / 2) - (filter_at.y() + parts.filter->height() / 2)) <= 2);
    QStringList menu_texts;
    for (auto* action : parts.menu->actions()) {
      menu_texts << action->text();
      CHECK(action->isCheckable());
      CHECK(action->menuRole() == QAction::NoRole);
    }
    CHECK(menu_texts == QStringList({QStringLiteral("Recent"), QStringLiteral("Name"), QStringLiteral("Type"),
                                     QStringLiteral("File size")}));

    // Oldest first.
    parts.direction->click();
    CHECK(parts.panel->recent_sort_reversed());
    CHECK(row_paths(*parts.list) == pick(recent, {4, 3, 2, 1, 0}));
    CHECK(parts.direction->toolTip().startsWith(QStringLiteral("Oldest first")));

    // Name: another key starts in its own order (A to Z).
    sort_action(parts, "startPanelRecentSortNameAction")->trigger();
    CHECK(parts.panel->recent_sort_key() == RecentFileSortKey::Name && !parts.panel->recent_sort_reversed());
    CHECK(sort_action(parts, "startPanelRecentSortNameAction")->isChecked());
    CHECK(!sort_action(parts, "startPanelRecentSortRecentAction")->isChecked());
    CHECK(parts.sort->text().startsWith(QStringLiteral("Sort: Name")));
    CHECK(row_paths(*parts.list) == pick(recent, {2, 4, 1, 0, 3}));
    parts.direction->click();
    CHECK(row_paths(*parts.list) == pick(recent, {3, 0, 1, 2, 4}));
    CHECK(parts.direction->toolTip().startsWith(QStringLiteral("Z to A")));

    // The filter narrows the sorted list and keeps its order.
    parts.filter->setText(QStringLiteral("alpha"));
    QApplication::processEvents();
    CHECK(row_paths(*parts.list) == pick(recent, {1, 2, 4}));
    parts.filter->setText(QStringLiteral(".png"));
    QApplication::processEvents();
    CHECK(row_paths(*parts.list) == pick(recent, {1, 2, 4}));
    parts.filter->clear();
    QApplication::processEvents();

    // Type: extension, then name.
    sort_action(parts, "startPanelRecentSortTypeAction")->trigger();
    CHECK(row_paths(*parts.list) == pick(recent, {3, 2, 4, 1, 0}));

    // File size: the sizes come from the background check the choice starts.
    sort_action(parts, "startPanelRecentSortSizeAction")->trigger();
    CHECK(parts.panel->recent_sort_key() == RecentFileSortKey::FileSize);
    CHECK(process_events_until([&] { return row_paths(*parts.list) == pick(recent, {1, 3, 4, 0, 2}); }, 8000));
    CHECK(parts.direction->toolTip().startsWith(QStringLiteral("Largest first")));
    parts.direction->click();
    CHECK(row_paths(*parts.list) == pick(recent, {2, 0, 4, 3, 1}));

    // The grid shows the same order.
    window.findChild<QToolButton*>(QStringLiteral("startPanelRecentGridViewButton"))->click();
    QApplication::processEvents();
    CHECK(parts.list->shows_cells());
    CHECK(row_paths(*parts.list) == pick(recent, {2, 0, 4, 3, 1}));
    window.findChild<QToolButton*>(QStringLiteral("startPanelRecentListViewButton"))->click();
    QApplication::processEvents();

    // The Open Recent menu stays newest first whatever the Home Screen shows.
    auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
    CHECK(recent_menu != nullptr);
    if (recent_menu != nullptr) {
      CHECK(patchy::test::ui::recent_menu_paths(*recent_menu) == recent);
    }

    // Stored as tokens.
    auto stored = patchy::ui::app_settings();
    CHECK(stored.value(QStringLiteral("startPanel/recentFilesSortKey")).toString() == QStringLiteral("size"));
    CHECK(stored.value(QStringLiteral("startPanel/recentFilesSortReversed")).toBool());
  }

  // A restart keeps the choice: smallest first, as soon as the sizes are in.
  {
    MainWindow window;
    patchy::test::ui::show_window_empty(window);
    auto parts = sort_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 5; }));
    CHECK(parts.panel->recent_sort_key() == RecentFileSortKey::FileSize && parts.panel->recent_sort_reversed());
    CHECK(parts.sort->text().startsWith(QStringLiteral("Sort: File size")));
    CHECK(sort_action(parts, "startPanelRecentSortSizeAction")->isChecked());
    CHECK(process_events_until([&] { return row_paths(*parts.list) == pick(recent, {2, 0, 4, 3, 1}); }, 8000));
  }

  // A token this build does not know (a newer build's key) reads as newest first.
  {
    auto store = patchy::ui::app_settings();
    store.setValue(QStringLiteral("startPanel/recentFilesSortKey"), QStringLiteral("dimensions"));
    store.setValue(QStringLiteral("startPanel/recentFilesSortReversed"), false);
    store.sync();
  }
  {
    MainWindow window;
    patchy::test::ui::show_window_empty(window);
    auto parts = sort_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 5; }));
    CHECK(parts.panel->recent_sort_key() == RecentFileSortKey::Recent);
    CHECK(row_paths(*parts.list) == recent);
  }
}

// A file opened or saved while another order is chosen: the list keeps that order and scrolls
// only as far as the new file's row.
void ui_start_panel_recent_sort_shows_the_newest_file_in_its_place() {
  SortTestSettings settings;
  QStringList recent;
  // Newest first: "zz-newest" is the newest file and the last by name.
  recent << write_sized(QStringLiteral("zz-newest.png"), 10);
  for (int index = 0; index < 40; ++index) {
    recent << write_sized(QStringLiteral("item-%1.png").arg(index, 2, 10, QLatin1Char('0')), 10);
  }
  settings.set_recent(recent);
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  window.resize(1280, 860);
  auto parts = sort_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 41; }));
  parts.panel->set_recent_sort(RecentFileSortKey::Name, false);
  QApplication::processEvents();
  CHECK(row_paths(*parts.list).last() == recent.first());
  parts.list->scrollToTop();
  QApplication::processEvents();
  const auto in_view = [&](const QString& path) {
    for (int row = 0; row < parts.list->count(); ++row) {
      if (auto* item = parts.list->item(row); item->data(kRecentPathRole).toString() == path) {
        return parts.list->viewport()->rect().intersects(parts.list->visualItemRect(item));
      }
    }
    return false;
  };
  // The box is shorter than 41 rows in this window, so the newest file starts out of view.
  CHECK(!in_view(recent.first()));
  parts.filter->setText(QStringLiteral("item"));
  QApplication::processEvents();
  parts.panel->show_newest_recent_file();
  QApplication::processEvents();
  CHECK(parts.filter->text().isEmpty());
  CHECK(row_paths(*parts.list).last() == recent.first());
  CHECK(in_view(recent.first()));
  // Newest first scrolls to the top, as it always did.
  parts.panel->set_recent_sort(RecentFileSortKey::Recent, false);
  parts.list->scrollToBottom();
  parts.panel->show_newest_recent_file();
  QApplication::processEvents();
  CHECK(parts.list->verticalScrollBar()->value() == 0);
}

// Sizes arrive from the background check after the rows are up: the order follows them and the
// keyboard stays on its file.
void ui_start_panel_recent_sort_sizes_arrive_without_moving_the_keyboard() {
  SortTestSettings settings;
  StartPanel panel;
  panel.resize(1000, 800);
  panel.show();
  const QStringList recent{QStringLiteral("C:/sizes/a.png"), QStringLiteral("C:/sizes/b.png"),
                           QStringLiteral("C:/sizes/c.png"), QStringLiteral("//patchy-test-host.invalid/share/d.png")};
  panel.set_recent_files(recent);
  QApplication::processEvents();
  auto parts = sort_parts(panel);
  const auto shown = parts.panel->recent_paths_in_order();
  CHECK(shown.size() == 4);
  panel.set_recent_sort(RecentFileSortKey::FileSize, false);
  // No sizes yet: the stored order.
  CHECK(parts.panel->recent_paths_in_order() == shown);
  // The keyboard on the second row.
  panel.activateWindow();
  parts.list->setFocus(Qt::TabFocusReason);
  parts.list->select_keyboard_path(shown[1]);
  CHECK(process_events_until([&] { return parts.list->keyboard_path() == shown[1]; }));
  // Sizes for three of them (the network file never gets one): largest first, the unknown last.
  QHash<QString, qint64> sizes{{shown[0], 10}, {shown[1], 30}, {shown[2], 20}};
  panel.set_recent_file_sizes(sizes);
  QApplication::processEvents();
  CHECK(row_paths(*parts.list) == (QStringList{shown[1], shown[2], shown[0], shown[3]}));
  CHECK(parts.list->keyboard_path() == shown[1]);
  // The same sizes again change nothing; a size that moves no entry refills nothing either.
  auto* first_item = parts.list->item(0);
  panel.set_recent_file_sizes(sizes);
  CHECK(parts.list->item(0) == first_item);
  sizes[shown[0]] = 11;
  panel.set_recent_file_sizes(sizes);
  CHECK(parts.list->item(0) == first_item);
  // Smallest first: the unknown still last.
  parts.direction->click();
  CHECK(row_paths(*parts.list) == (QStringList{shown[0], shown[2], shown[1], shown[3]}));
  CHECK(parts.list->keyboard_path() == shown[1]);
  // Sizes for another order are kept for later but move nothing now.
  panel.set_recent_sort(RecentFileSortKey::Recent, false);
  panel.set_recent_file_sizes({{shown[3], 99}});
  CHECK(row_paths(*parts.list) == shown);
}

// --- Layout ---------------------------------------------------------------------------------

// A narrow panel puts the Sort pair on a line under the header; the floor stays what the
// header without it needs.
void ui_start_panel_recent_sort_goes_under_the_header_when_narrow() {
  SortTestSettings settings;
  QStringList recent;
  for (int index = 0; index < 6; ++index) {
    recent << write_sized(QStringLiteral("narrow-%1.png").arg(index), 10 + index);
  }
  settings.set_recent(recent);
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  window.resize(1280, 860);
  auto parts = sort_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 6; }));
  parts.panel->set_recent_sort(RecentFileSortKey::FileSize, false);  // the longest English text
  process_events_for(50);
  CHECK(parts.panel->sort_beside_filter());
  const auto floor = parts.panel->minimumSizeHint();
  std::cout << "[i793] Home Screen floor " << floor.width() << " x " << floor.height() << "\n";
  CHECK(floor.width() >= 300 && floor.width() <= 480);

  window.resize(120, 860);
  process_events_for(50);
  std::cout << "[i793] narrowest panel " << parts.panel->width() << " px, sort beside filter "
            << parts.panel->sort_beside_filter() << "\n";
  CHECK(!parts.panel->sort_beside_filter());
  CHECK(parts.sort->isVisible() && parts.direction->isVisible());
  const auto inside = [&](QWidget* widget) {
    const QRect rect(widget->mapTo(parts.panel, QPoint(0, 0)), widget->size());
    return rect.left() >= 0 && rect.right() < parts.panel->width() && widget->width() >= widget->sizeHint().width();
  };
  CHECK(inside(parts.sort) && inside(parts.direction) && inside(parts.filter));
  // Under the filter's line, above the box, right-aligned with the box.
  const auto sort_rect = QRect(parts.sort->mapTo(parts.panel, QPoint(0, 0)), parts.sort->size());
  const auto direction_rect = QRect(parts.direction->mapTo(parts.panel, QPoint(0, 0)), parts.direction->size());
  const auto filter_rect = QRect(parts.filter->mapTo(parts.panel, QPoint(0, 0)), parts.filter->size());
  const auto box_rect = QRect(parts.list->mapTo(parts.panel, QPoint(0, 0)), parts.list->size());
  CHECK(sort_rect.top() > filter_rect.bottom());
  CHECK(sort_rect.bottom() < box_rect.top());
  CHECK(std::abs(direction_rect.right() - box_rect.right()) <= 2);
  CHECK(patchy::test::ui::clipped_labels(*parts.panel).isEmpty());
  CHECK(parts.panel->minimumSizeHint().width() == floor.width());
  save_widget_artifact("issue793_home_sort_narrow", window);

  // Wide again: back beside the filter, in the header's tab order.
  window.resize(1280, 860);
  process_events_for(50);
  CHECK(parts.panel->sort_beside_filter());
  parts.filter->setFocus(Qt::TabFocusReason);
  QTest::keyClick(parts.filter, Qt::Key_Tab);
  CHECK(QApplication::focusWidget() == parts.sort);
  QTest::keyClick(parts.sort, Qt::Key_Tab);
  CHECK(QApplication::focusWidget() == parts.direction);
  // Space on the direction button reverses the order.
  QTest::keyClick(parts.direction, Qt::Key_Space);
  QApplication::processEvents();
  CHECK(parts.panel->recent_sort_reversed());
}

// The Home Screen shots for the issue (GitHub issue 793): list, grid, by name and by size.
void ui_start_panel_recent_sort_issue_shots() {
  SortTestSettings settings;
  QStringList recent;
  const char* names[] = {"beach-sunset.jpg", "Logo final.png", "IMG_1024.jpg", "poster_v2.png",
                         "IMG_998.jpg",      "map sketch.png", "banner.webp",  "avatar.png"};
  int bytes = 900;
  for (const char* name : names) {
    recent << write_sized(QStringLiteral("shots/") + QLatin1String(name), bytes);
    bytes = (bytes * 7) % 5000 + 100;
  }
  settings.set_recent(recent);
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  window.resize(900, 700);
  auto parts = sort_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 8; }));
  parts.panel->set_recent_sort(RecentFileSortKey::Name, false);
  process_events_for(50);
  save_widget_artifact("issue793_home_sort_name_list", window);
  // The menu as it drops from the button (popup, not exec: nothing waits on it).
  parts.menu->popup(parts.sort->mapToGlobal(QPoint(0, parts.sort->height())));
  process_events_for(50);
  CHECK(parts.menu->isVisible());
  save_widget_artifact("issue793_home_sort_menu", *parts.menu);
  parts.menu->close();
  parts.panel->set_recent_sort(RecentFileSortKey::FileSize, false);
  // The largest file (4900 bytes) first once the background check has the sizes.
  CHECK(process_events_until([&] { return row_paths(*parts.list).first() == recent[2]; }, 8000));
  window.findChild<QToolButton*>(QStringLiteral("startPanelRecentGridViewButton"))->click();
  process_events_for(300);
  save_widget_artifact("issue793_home_sort_size_grid", window);
}

// --- Drawn whole --------------------------------------------------------------------------

// The Sort button and its arrow are as tall as List and Grid, level with them, and nothing of
// them is cut off by the widget they sit in (GitHub issue 793 follow-up: their bottom border was
// missing), beside the filter and on their own line, in both themes and at the largest text
// size.
void ui_start_panel_recent_sort_buttons_are_drawn_whole() {
  SortTestSettings settings;
  QStringList recent;
  for (int index = 0; index < 4; ++index) {
    recent << write_sized(QStringLiteral("whole-%1.png").arg(index), 10 + index);
  }
  settings.set_recent(recent);
  const auto rect_in = [](QWidget* widget, QWidget* root) {
    return QRect(widget->mapTo(root, QPoint(0, 0)), widget->size());
  };
  const auto check_whole = [&](MainWindow& window, const char* where) {
    auto parts = sort_parts(window);
    auto* list_button = window.findChild<QToolButton*>(QStringLiteral("startPanelRecentListViewButton"));
    CHECK(list_button != nullptr);
    if (list_button == nullptr) {
      return;
    }
    const auto list_rect = rect_in(list_button, parts.panel);
    for (QWidget* button : {static_cast<QWidget*>(parts.sort), static_cast<QWidget*>(parts.direction)}) {
      const auto rect = rect_in(button, parts.panel);
      const auto visible = button->visibleRegion().boundingRect();
      std::cout << "[i793] " << where << ' ' << button->objectName().toStdString() << " at " << rect.top() << ", "
                << rect.width() << " x " << rect.height() << ", visible " << visible.width() << " x "
                << visible.height() << "; List at " << list_rect.top() << ", height " << list_rect.height() << "\n";
      CHECK(rect.height() == list_rect.height());
      CHECK(visible == button->rect());
      if (parts.panel->sort_beside_filter()) {
        CHECK(rect.top() == list_rect.top());
      }
    }
    CHECK(rect_in(parts.sort, parts.panel).top() == rect_in(parts.direction, parts.panel).top());
  };
  const auto check_window = [&](const char* wide, const char* narrow) {
    MainWindow window;
    patchy::test::ui::show_window_empty(window);
    window.resize(1280, 860);
    auto parts = sort_parts(window);
    CHECK(process_events_until([&] { return parts.list->count() == 4; }));
    process_events_for(50);
    CHECK(parts.panel->sort_beside_filter());
    check_whole(window, wide);
    window.resize(120, 860);
    process_events_for(50);
    CHECK(!parts.panel->sort_beside_filter());
    check_whole(window, narrow);
    // And back: beside the filter again, whole.
    window.resize(1280, 860);
    process_events_for(50);
    CHECK(parts.panel->sort_beside_filter());
    check_whole(window, wide);
  };
  check_window("dark wide", "dark narrow");
  {
    patchy::test::ui::ColorSchemeRestorer light(patchy::ui::ColorSchemePreference::Light);
    check_window("light wide", "light narrow");
  }
  {
    // The largest text size, as Preferences applies it at startup.
    SettingsValueRestorer restore_text_size(QStringLiteral("preferences/uiTextSizePercent"));
    const int previous = patchy::ui::ui_text_size_percent();
    const QFont base = QApplication::font();
    patchy::ui::set_stored_ui_text_size_percent(patchy::ui::kMaxUiTextSizePercent);
    patchy::ui::set_ui_text_size_percent(patchy::ui::kMaxUiTextSizePercent);
    QApplication::setFont(patchy::ui::ui_text_scaled_font(base));
    check_window("125% wide", "125% narrow");
    patchy::ui::set_ui_text_size_percent(previous);
    QApplication::setFont(base);
  }
}

// --- Badges: the value the order is by --------------------------------------------------------

// The badge text: rough sizes at the unit boundaries, extensions in capitals, nothing for Recent
// and Name or for a size not known yet (GitHub issue 793 follow-up).
void ui_recent_file_badge_text_sizes_and_types() {
  using patchy::ui::recent_file_badge_text;
  using patchy::ui::recent_file_size_badge_text;
  QLocale locale;
  locale.setNumberOptions(QLocale::OmitGroupSeparator);
  const auto number = [&](double value, int decimals) { return locale.toString(value, 'f', decimals); };
  const auto check = [](const QString& got, const QString& expected) {
    if (got != expected) {
      std::cout << "[i793] badge '" << got.toStdString() << "', expected '" << expected.toStdString() << "'\n";
    }
    CHECK(got == expected);
  };
  check(recent_file_size_badge_text(0), QStringLiteral("0 B"));
  check(recent_file_size_badge_text(850), QStringLiteral("850 B"));
  check(recent_file_size_badge_text(1023), QStringLiteral("1023 B"));
  check(recent_file_size_badge_text(1024), number(1.0, 1) + QStringLiteral(" KB"));
  check(recent_file_size_badge_text(1536), number(1.5, 1) + QStringLiteral(" KB"));
  check(recent_file_size_badge_text(10 * 1024), QStringLiteral("10 KB"));
  check(recent_file_size_badge_text(850 * 1024), QStringLiteral("850 KB"));
  // Just under a megabyte rounds to the next unit, never "1024 KB".
  check(recent_file_size_badge_text(1024 * 1024 - 1), number(1.0, 1) + QStringLiteral(" MB"));
  check(recent_file_size_badge_text(qint64{1363149}), number(1.3, 1) + QStringLiteral(" MB"));
  check(recent_file_size_badge_text(qint64{12} * 1024 * 1024), QStringLiteral("12 MB"));
  check(recent_file_size_badge_text(qint64{5} * 1024 * 1024 * 1024), number(5.0, 1) + QStringLiteral(" GB"));
  check(recent_file_size_badge_text(-1), QString());
  const auto path = QStringLiteral("C:/work/poster.final.Psd");
  check(recent_file_badge_text(RecentFileSortKey::Type, path, 10), QStringLiteral("PSD"));
  check(recent_file_badge_text(RecentFileSortKey::Type, QStringLiteral("C:/work/readme"), 10), QString());
  check(recent_file_badge_text(RecentFileSortKey::FileSize, path, 2048), number(2.0, 1) + QStringLiteral(" KB"));
  check(recent_file_badge_text(RecentFileSortKey::FileSize, path, -1), QString());
  check(recent_file_badge_text(RecentFileSortKey::Recent, path, 2048), QString());
  check(recent_file_badge_text(RecentFileSortKey::Name, path, 2048), QString());

  // In a cell the badge sits in the picture's bottom right corner, clear of the remove button
  // (top right) and the open marker (top left), at any cell size.
  for (const int width : {150, 200, 260}) {
    const QRect cell(10, 20, width, RecentFileList::grid_cell_height(width));
    const auto picture = RecentFileList::grid_picture_rect(cell);
    const auto badge = RecentFileList::grid_badge_rect(cell, RecentFileList::grid_badge_size(
                                                                 QStringLiteral("1023 KB"), QApplication::font()));
    CHECK(picture.contains(badge));
    CHECK(!badge.intersects(RecentFileList::grid_remove_button_rect(cell)));
    CHECK(badge.top() > picture.center().y());
    CHECK(badge.left() > picture.center().x() - badge.width());
  }
}

// The rows carry the value the order is by; the cells and rows draw it.
void ui_start_panel_recent_sort_badges_show_the_sorted_value() {
  SortTestSettings settings;
  const QStringList recent{write_sized(QStringLiteral("badges/Beta.psd"), 500),
                           write_sized(QStringLiteral("badges/alpha10.png"), 4000),
                           write_sized(QStringLiteral("badges/gamma.jpg"), 3000),
                           write_sized(QStringLiteral("badges/readme"), 1500)};
  settings.set_recent(recent);
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  window.resize(1280, 860);
  auto parts = sort_parts(window);
  CHECK(process_events_until([&] { return parts.list->count() == 4; }));
  const auto badges = [&] {
    QStringList texts;
    for (const auto& path : recent) {
      for (int row = 0; row < parts.list->count(); ++row) {
        if (parts.list->item(row)->data(kRecentPathRole).toString() == path) {
          texts << parts.list->item(row)->data(patchy::ui::kRecentBadgeRole).toString();
        }
      }
    }
    return texts;
  };
  // Recent and Name: none.
  CHECK(badges() == QStringList({QString(), QString(), QString(), QString()}));
  parts.panel->set_recent_sort(RecentFileSortKey::Name, false);
  CHECK(badges() == QStringList({QString(), QString(), QString(), QString()}));
  // Type: the extension; none for a file without one.
  parts.panel->set_recent_sort(RecentFileSortKey::Type, false);
  CHECK(badges() == QStringList({QStringLiteral("PSD"), QStringLiteral("PNG"), QStringLiteral("JPG"), QString()}));
  // File size: the rough size, once the background check has it.
  QStringList sizes;
  for (const qint64 bytes : {500, 4000, 3000, 1500}) {
    sizes << patchy::ui::recent_file_size_badge_text(bytes);
  }
  parts.panel->set_recent_sort(RecentFileSortKey::FileSize, false);
  CHECK(process_events_until([&] { return badges() == sizes; }, 8000));

  // A list row draws it at its right end: the row's right part differs from the Name order's.
  const auto row_right = [&](int row) {
    parts.list->viewport()->repaint();
    const auto rect = parts.list->visualItemRect(parts.list->item(row));
    const QRect right(rect.right() - 90, rect.top(), 80, rect.height() / 2);
    return parts.list->viewport()->grab(right).toImage();
  };
  CHECK(!parts.list->shows_cells());
  const QImage size_row = row_right(0);
  parts.panel->set_recent_sort(RecentFileSortKey::Name, false);
  const QImage name_row = row_right(0);
  CHECK(size_row != name_row);

  // A grid cell draws it over its picture's bottom right corner.
  window.findChild<QToolButton*>(QStringLiteral("startPanelRecentGridViewButton"))->click();
  QApplication::processEvents();
  CHECK(parts.list->shows_cells());
  process_events_for(300);  // the cells' pictures settle (these files have none)
  const auto badge_area = [&] {
    parts.list->viewport()->repaint();
    const auto cell = parts.list->visualItemRect(parts.list->item(0));
    return parts.list->viewport()->grab(RecentFileList::grid_badge_rect(cell, QSize(40, 16))).toImage();
  };
  const QImage no_badge = badge_area();
  parts.panel->set_recent_sort(RecentFileSortKey::FileSize, false);
  CHECK(process_events_until([&] { return badges() == sizes; }, 8000));
  CHECK(badge_area() != no_badge);
  save_widget_artifact("issue793_home_badges_size_grid", window);
  window.findChild<QToolButton*>(QStringLiteral("startPanelRecentListViewButton"))->click();
}

// A size not known yet has no badge; its badge appears when the size arrives, and only that
// row's data changes.
void ui_start_panel_recent_sort_badges_wait_for_their_sizes() {
  SortTestSettings settings;
  StartPanel panel;
  panel.resize(1000, 800);
  panel.show();
  panel.set_recent_files({QStringLiteral("C:/sizes/a.png"), QStringLiteral("C:/sizes/b.png")});
  QApplication::processEvents();
  auto parts = sort_parts(panel);
  const auto shown = parts.panel->recent_paths_in_order();
  panel.set_recent_sort(RecentFileSortKey::FileSize, false);
  CHECK(parts.list->item(0)->data(patchy::ui::kRecentBadgeRole).toString().isEmpty());
  CHECK(parts.list->item(1)->data(patchy::ui::kRecentBadgeRole).toString().isEmpty());
  auto* first_item = parts.list->item(0);
  // A size for the first entry only, which keeps its place: no refill, one badge.
  panel.set_recent_file_sizes({{shown[0], 2048}});
  CHECK(parts.list->item(0) == first_item);
  CHECK(parts.list->item(0)->data(patchy::ui::kRecentBadgeRole).toString() ==
        patchy::ui::recent_file_size_badge_text(2048));
  CHECK(parts.list->item(1)->data(patchy::ui::kRecentBadgeRole).toString().isEmpty());
}

// --- The 500-entry list -----------------------------------------------------------------------

void ui_recent_files_keep_five_hundred_entries() {
  SortTestSettings settings;
  QStringList recent;
  for (int index = 0; index < 505; ++index) {
    recent << write_sized(QStringLiteral("cap/cap-%1.png").arg(index, 3, 10, QLatin1Char('0')), 1);
  }
  settings.set_recent(recent);
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  auto parts = sort_parts(window);
  // The Home Screen and the stored list hold the newest 500.
  CHECK(process_events_until([&] { return parts.list->count() == 500; }));
  CHECK(row_paths(*parts.list) == recent.mid(0, 500));
  // Recording another file pushes the oldest one out of the stored list.
  const auto newest = write_sized(QStringLiteral("cap/cap-new.png"), 1);
  patchy::ui::MainWindowTestAccess::add_recent_file(window, newest);
  QApplication::processEvents();
  const auto stored = patchy::ui::app_settings().value(QStringLiteral("recentFiles")).toStringList();
  CHECK(stored.size() == 500);
  CHECK(stored.first() == newest);
  CHECK(!stored.contains(recent[499]));
  CHECK(process_events_until([&] { return row_paths(*parts.list).first() == newest; }));
  CHECK(parts.list->count() == 500);
}

}  // namespace

std::vector<patchy::test::TestCase> start_panel_sort_tests() {
  return {
      {"ui_recent_file_sort_orders_keys_directions_and_ties", ui_recent_file_sort_orders_keys_directions_and_ties},
      {"ui_start_panel_recent_sort_menu_orders_and_persists", ui_start_panel_recent_sort_menu_orders_and_persists},
      {"ui_start_panel_recent_sort_shows_the_newest_file_in_its_place",
       ui_start_panel_recent_sort_shows_the_newest_file_in_its_place},
      {"ui_start_panel_recent_sort_sizes_arrive_without_moving_the_keyboard",
       ui_start_panel_recent_sort_sizes_arrive_without_moving_the_keyboard},
      {"ui_start_panel_recent_sort_goes_under_the_header_when_narrow",
       ui_start_panel_recent_sort_goes_under_the_header_when_narrow},
      {"ui_start_panel_recent_sort_issue_shots", ui_start_panel_recent_sort_issue_shots},
      {"ui_start_panel_recent_sort_buttons_are_drawn_whole", ui_start_panel_recent_sort_buttons_are_drawn_whole},
      {"ui_recent_file_badge_text_sizes_and_types", ui_recent_file_badge_text_sizes_and_types},
      {"ui_start_panel_recent_sort_badges_show_the_sorted_value",
       ui_start_panel_recent_sort_badges_show_the_sorted_value},
      {"ui_start_panel_recent_sort_badges_wait_for_their_sizes",
       ui_start_panel_recent_sort_badges_wait_for_their_sizes},
      {"ui_recent_files_keep_five_hundred_entries", ui_recent_files_keep_five_hundred_entries},
  };
}
