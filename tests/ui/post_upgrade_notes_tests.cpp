#include "app_shell_test_support.hpp"
#include "ui/app_settings.hpp"
#include "ui/update_available_dialog.hpp"
#include "ui/update_checker.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include "patchy_version.hpp"

#include <QCheckBox>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimer>

#include <functional>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::app_shell_support::run_preferences_dialog;

const QString kLastRunVersionKey = QStringLiteral("updates/lastRunVersion");
const QString kNeverShowKey = QStringLiteral("updates/neverShowReleaseNotes");

// What the What's New dialog showed while `open` ran: the release headings in order, the
// state of Never show again on opening, and whether it opened at all. `inspect` runs with the
// dialog still open.
struct NotesDialogView {
  bool opened{false};
  QStringList versions;
  bool never_checked{false};
  bool older_versions_line{false};
};

NotesDialogView view_notes_dialog(const std::function<void()>& open,
                                  const std::function<void(QDialog&, QCheckBox&)>& inspect = {}) {
  NotesDialogView view;
  QObject scope;
  QTimer::singleShot(0, &scope, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("postUpgradeNotesDialog"));
    CHECK(dialog != nullptr);
    auto close = qScopeGuard([dialog] { dialog->reject(); });
    view.opened = true;
    auto* notes = dialog->findChild<QTextBrowser*>();
    CHECK(notes != nullptr);
    for (auto block = notes->document()->begin(); block.isValid(); block = block.next()) {
      if (block.blockFormat().headingLevel() == 3 && block.text().startsWith(QStringLiteral("Version "))) {
        view.versions.push_back(block.text().section(QLatin1Char(' '), 1, 1));
      }
      if (block.text() == QStringLiteral("Older versions are in the full release notes.")) {
        view.older_versions_line = true;
      }
    }
    auto* never = dialog->findChild<QCheckBox*>(QStringLiteral("postUpgradeNotesNeverCheck"));
    CHECK(never != nullptr);
    view.never_checked = never->isChecked();
    if (inspect) {
      inspect(*dialog, *never);
    }
  }));
  open();
  return view;
}

void ui_post_upgrade_notes_record_and_display_offline() {
  QTemporaryDir profile;
  CHECK(profile.isValid());
  const auto path = profile.filePath(QStringLiteral("Patchy.ini"));
  QWidget parent;

  // Each launch reopens the same on-disk profile. Collect only release headings.
  const auto launch = [&](const QString& version, bool opt_out = false, bool profile_existed = true) {
    QSettings settings(path, QSettings::IniFormat);
    const auto view = view_notes_dialog(
        [&] { patchy::ui::show_upgrade_notes_if_due(parent, settings, version, profile_existed); },
        [&](QDialog& dialog, QCheckBox& never) {
          if (version == QStringLiteral("1.50")) {
            save_widget_artifact("post_upgrade_notes", dialog);
          }
          CHECK(!never.isChecked());
          if (opt_out) {
            never.click();
          }
        });
    return view.versions;
  };
  // A new profile records the version and shows nothing.
  CHECK(launch(QStringLiteral("1.34"), false, /*profile_existed=*/false).isEmpty());
  CHECK(QSettings(path, QSettings::IniFormat).value(kLastRunVersionKey).toString() == QStringLiteral("1.34"));
  const auto long_jump = launch(QStringLiteral("1.46"));
  CHECK(long_jump.size() == 12);
  for (int i = 0; i < 12; ++i) {
    CHECK(long_jump[i] == QStringLiteral("1.%1").arg(46 - i));
  }
  CHECK(launch(QStringLiteral("1.47")) == QStringList{QStringLiteral("1.47")});
  CHECK(launch(QStringLiteral("1.47")).isEmpty());
  const QStringList crossed{QStringLiteral("1.50"), QStringLiteral("1.49"), QStringLiteral("1.48")};
  CHECK(launch(QStringLiteral("1.50"), true) == crossed);
  CHECK(launch(QStringLiteral("1.50")).isEmpty());
  CHECK(launch(QStringLiteral("1.48")).isEmpty());
  CHECK(QSettings(path, QSettings::IniFormat).value(kLastRunVersionKey).toString() == QStringLiteral("1.50"));
  CHECK(launch(QStringLiteral("1.51")).isEmpty());
  CHECK(QSettings(path, QSettings::IniFormat).value(kLastRunVersionKey).toString() == QStringLiteral("1.51"));
}

// GitHub issue 811: Patchy 1.51 and earlier kept no version record. A profile that held
// settings before the run and has no record shows the running version's notes once; a new
// profile stays silent, and so does a profile whose owner turned the dialog off.
void ui_post_upgrade_notes_old_profile_shows_the_running_version_once() {
  QTemporaryDir profiles;
  CHECK(profiles.isValid());
  QWidget parent;
  const auto launch = [&](const QString& path, const QString& version, bool profile_existed) {
    QSettings settings(path, QSettings::IniFormat);
    return view_notes_dialog(
        [&] { patchy::ui::show_upgrade_notes_if_due(parent, settings, version, profile_existed); });
  };
  const auto recorded = [](const QString& path) {
    return QSettings(path, QSettings::IniFormat).value(kLastRunVersionKey).toString();
  };

  // An older Patchy's profile: other settings, no version record.
  const auto old_profile = profiles.filePath(QStringLiteral("old.ini"));
  {
    QSettings existing(old_profile, QSettings::IniFormat);
    existing.setValue(QStringLiteral("updates/checkOnStartup"), false);
  }
  const auto first = launch(old_profile, QStringLiteral("1.50"), true);
  CHECK(first.opened);
  CHECK(first.versions == QStringList{QStringLiteral("1.50")});
  CHECK(first.older_versions_line);
  CHECK(!first.never_checked);
  CHECK(recorded(old_profile) == QStringLiteral("1.50"));
  // Once: the next start of the same version, and of an older copy, is silent.
  CHECK(!launch(old_profile, QStringLiteral("1.50"), true).opened);
  CHECK(!launch(old_profile, QStringLiteral("1.49"), true).opened);
  // From here on the record drives it, as for any upgrade.
  CHECK(launch(old_profile, QStringLiteral("1.51"), true).versions == QStringList{QStringLiteral("1.51")});

  // A new profile: nothing to compare, nothing shown, the version recorded.
  const auto new_profile = profiles.filePath(QStringLiteral("new.ini"));
  CHECK(!launch(new_profile, QStringLiteral("1.50"), false).opened);
  CHECK(recorded(new_profile) == QStringLiteral("1.50"));
  CHECK(!launch(new_profile, QStringLiteral("1.50"), true).opened);

  // An old profile with the dialog turned off: recorded, never shown, the choice kept.
  const auto quiet_profile = profiles.filePath(QStringLiteral("quiet.ini"));
  {
    QSettings existing(quiet_profile, QSettings::IniFormat);
    existing.setValue(kNeverShowKey, true);
  }
  CHECK(!launch(quiet_profile, QStringLiteral("1.50"), true).opened);
  CHECK(recorded(quiet_profile) == QStringLiteral("1.50"));
  CHECK(QSettings(quiet_profile, QSettings::IniFormat).value(kNeverShowKey).toBool());
  CHECK(!launch(quiet_profile, QStringLiteral("1.51"), true).opened);
}

// Help > What's New opens the same dialog at any time, also with the dialog turned off: the
// running version first, then the releases before it.
void ui_help_whats_new_opens_the_notes_dialog() {
  SettingsValueRestorer restore_never(kNeverShowKey);
  SettingsValueRestorer restore_version(kLastRunVersionKey);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(kNeverShowKey);
    settings.setValue(kLastRunVersionKey, QStringLiteral(PATCHY_VERSION));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  auto* action = require_action(window, "helpWhatsNewAction");
  CHECK(action->menuRole() == QAction::NoRole);
  CHECK(action->text() == QStringLiteral("What's &New"));
  // In the Help menu, directly above About Patchy.
  QMenu* help_menu = nullptr;
  for (auto* menu_action : window.menuBar()->actions()) {
    if (auto* menu = menu_action->menu(); menu != nullptr && menu->actions().contains(action)) {
      help_menu = menu;
    }
  }
  CHECK(help_menu != nullptr);
  CHECK(help_menu->menuAction()->text() == QStringLiteral("&Help"));
  const auto entries = help_menu->actions();
  const auto index = entries.indexOf(action);
  CHECK(index > 0 && index + 1 < entries.size());
  CHECK(entries[index + 1] == require_action(window, "helpAboutAction"));
  CHECK(entries[index - 1]->isSeparator());

  QList<QImage> strips;
  help_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  help_menu->setActiveAction(action);
  QApplication::processEvents();
  strips << help_menu->grab().toImage();
  help_menu->hide();
  QApplication::processEvents();

  const auto view = view_notes_dialog([&] { action->trigger(); }, [&](QDialog& dialog, QCheckBox& never) {
    CHECK(dialog.windowTitle() == QStringLiteral("What's New"));
    strips << capture_widget_artifact("issue811_whats_new_dialog", dialog);
    never.click();
  });
  CHECK(view.opened);
  CHECK(!view.never_checked);
  save_stacked_artifact("issue811_help_whats_new", strips);
  // The running version leads; kReleaseNotesMaxVersions in all, newest first, and the closing
  // line points at the rest.
  CHECK(view.versions.size() == patchy::ui::kReleaseNotesMaxVersions);
  CHECK(!view.versions.isEmpty() && view.versions.front() == QStringLiteral(PATCHY_VERSION));
  for (qsizetype i = 1; i < view.versions.size(); ++i) {
    CHECK(patchy::ui::update_version_is_newer(view.versions[i - 1], view.versions[i]));
  }
  CHECK(view.older_versions_line);
  // With the dialog turned off the command still opens it, the same releases listed. The box
  // shows the stored choice, and opening the dialog by hand changes no setting.
  CHECK(patchy::ui::app_settings().value(kNeverShowKey).toBool());
  const auto turned_off = view_notes_dialog([&] { action->trigger(); });
  CHECK(turned_off.opened);
  CHECK(turned_off.never_checked);
  CHECK(turned_off.versions == view.versions);
  CHECK(patchy::ui::app_settings().value(kNeverShowKey).toBool());
  CHECK(patchy::ui::app_settings().value(kLastRunVersionKey).toString() == QStringLiteral(PATCHY_VERSION));
}

// Preferences > "Show What's New after an update" and the dialog's Never show again box are
// one setting (updates/neverShowReleaseNotes, stored inverted).
void ui_whats_new_preference_round_trips_with_the_dialog_checkbox() {
  SettingsValueRestorer restore_never(kNeverShowKey);
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(kNeverShowKey);
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);  // as a new profile shows the row
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  const auto stored_never = [] { return patchy::ui::app_settings().value(kNeverShowKey, false).toBool(); };
  const auto find_check = [](QDialog& dialog) {
    auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("preferencesShowWhatsNewCheck"));
    CHECK(check != nullptr);
    return check;
  };
  const auto open_notes = [&](const std::function<void(QCheckBox&)>& with_never) {
    return view_notes_dialog([&] { require_action(window, "helpWhatsNewAction")->trigger(); },
                             [&](QDialog&, QCheckBox& never) { with_never(never); });
  };

  // On by default. Unticking it and pressing OK turns the dialog off; an unchanged box
  // writes nothing.
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check->isChecked());
    CHECK(check->text() == QStringLiteral("Show What's New after an update"));
    if (auto* group = check->parentWidget(); group != nullptr) {
      const QRect around(0, std::max(0, check->y() - 70), group->width(), check->height() + 140);
      save_stacked_artifact("issue811_whats_new_preference", {group->grab(around).toImage()});
    }
  });
  CHECK(!patchy::ui::app_settings().contains(kNeverShowKey));
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) { find_check(dialog)->setChecked(false); });
  CHECK(stored_never());
  CHECK(!patchy::ui::release_notes_after_update_enabled(patchy::ui::app_settings()));

  // The dialog's box shows that, and clearing it there turns the dialog back on.
  auto view = open_notes([](QCheckBox& never) { never.click(); });
  CHECK(view.opened && view.never_checked);
  CHECK(!stored_never());
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(check->isChecked());
    check->setChecked(false);  // Cancel discards it
  });
  CHECK(!stored_never());

  // Never show again in the dialog unticks the Preferences box; ticking it there and
  // pressing OK brings the dialog back.
  view = open_notes([](QCheckBox& never) { never.click(); });
  CHECK(view.opened && !view.never_checked);
  CHECK(stored_never());
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(!check->isChecked());
    check->setChecked(true);
  });
  CHECK(!stored_never());
  CHECK(patchy::ui::release_notes_after_update_enabled(patchy::ui::app_settings()));
  view = open_notes([](QCheckBox&) {});
  CHECK(view.opened && !view.never_checked);
}

}  // namespace

std::vector<patchy::test::TestCase> post_upgrade_notes_tests() {
  return {{"ui_post_upgrade_notes_record_and_display_offline", ui_post_upgrade_notes_record_and_display_offline},
          {"ui_post_upgrade_notes_old_profile_shows_the_running_version_once",
           ui_post_upgrade_notes_old_profile_shows_the_running_version_once},
          {"ui_help_whats_new_opens_the_notes_dialog", ui_help_whats_new_opens_the_notes_dialog},
          {"ui_whats_new_preference_round_trips_with_the_dialog_checkbox",
           ui_whats_new_preference_round_trips_with_the_dialog_checkbox}};
}
