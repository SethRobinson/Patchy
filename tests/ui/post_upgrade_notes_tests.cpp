#include "app_shell_test_support.hpp"
#include "ui/app_settings.hpp"
#include "ui/update_available_dialog.hpp"
#include "ui/update_checker.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include "patchy_version.hpp"

#include "ui/dialog_utils.hpp"

#include <QCheckBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimer>
#include <QWindow>

#include <functional>
#include <optional>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::app_shell_support::run_preferences_dialog;

const QString kLastRunVersionKey = QStringLiteral("updates/lastRunVersion");
const QString kNeverShowKey = QStringLiteral("updates/neverShowReleaseNotes");

// What the What's New dialog showed while `open` ran: the release headings in order, whether
// it has the opt-out box and that box's state on opening, and whether it opened at
// all. `inspect` runs with the dialog still open; its box is null when the dialog has none.
struct NotesDialogView {
  bool opened{false};
  QStringList versions;
  bool has_never_box{false};
  bool never_checked{false};
  bool older_versions_line{false};
};

NotesDialogView view_notes_dialog(const std::function<void()>& open,
                                  const std::function<void(QDialog&, QCheckBox*)>& inspect = {}) {
  NotesDialogView view;
  // Polled: with a showing parent the upgrade dialog opens only after the parent has settled
  // (wait_for_window_to_settle), some event-loop turns into `open`. A dialog that never opens
  // leaves the timer to end with this scope.
  QTimer poll;
  poll.setInterval(5);
  QObject::connect(&poll, &QTimer::timeout, &poll, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("postUpgradeNotesDialog"));
    if (dialog == nullptr || !dialog->isVisible()) {
      return;
    }
    poll.stop();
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
    view.has_never_box = never != nullptr;
    view.never_checked = never != nullptr && never->isChecked();
    if (inspect) {
      inspect(*dialog, never);
    }
  }));
  poll.start();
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
        [&](QDialog& dialog, QCheckBox* never) {
          if (version == QStringLiteral("1.50")) {
            save_widget_artifact("post_upgrade_notes", dialog);
          }
          CHECK(never != nullptr);
          CHECK(!never->isChecked());
          if (opt_out) {
            never->click();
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
  CHECK(first.has_never_box);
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

// Help > What's New opens the same notes at any time, also with the dialog turned off: the
// running version first, then the releases before it. It has no opt-out box (GitHub
// issue 811, second follow-up): the user asked for the notes, and Preferences holds the setting.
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

  const auto view = view_notes_dialog([&] { action->trigger(); }, [&](QDialog& dialog, QCheckBox* never) {
    CHECK(dialog.windowTitle() == QStringLiteral("What's New"));
    CHECK(never == nullptr);
    CHECK(dialog.findChildren<QCheckBox*>().isEmpty());
    strips << capture_widget_artifact("issue811_whats_new_dialog", dialog);
  });
  CHECK(view.opened);
  CHECK(!view.has_never_box);
  save_stacked_artifact("issue811_help_whats_new", strips);
  // The running version leads; kReleaseNotesMaxVersions in all, newest first, and the closing
  // line points at the rest.
  CHECK(view.versions.size() == patchy::ui::kReleaseNotesMaxVersions);
  CHECK(!view.versions.isEmpty() && view.versions.front() == QStringLiteral(PATCHY_VERSION));
  for (qsizetype i = 1; i < view.versions.size(); ++i) {
    CHECK(patchy::ui::update_version_is_newer(view.versions[i - 1], view.versions[i]));
  }
  CHECK(view.older_versions_line);
  // Opening the notes by hand changes no setting.
  CHECK(!patchy::ui::app_settings().contains(kNeverShowKey));
  // With the dialog turned off the command still opens it, the same releases listed, and
  // leaves the choice as it is.
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(kNeverShowKey, true);
    settings.sync();
  }
  const auto turned_off = view_notes_dialog([&] { action->trigger(); });
  CHECK(turned_off.opened);
  CHECK(!turned_off.has_never_box);
  CHECK(turned_off.versions == view.versions);
  CHECK(patchy::ui::app_settings().value(kNeverShowKey).toBool());
  CHECK(patchy::ui::app_settings().value(kLastRunVersionKey).toString() == QStringLiteral(PATCHY_VERSION));
}

// Preferences > "Show What's New after an update" and the opt-out box of the dialog
// after an upgrade are one setting (updates/neverShowReleaseNotes, stored inverted).
void ui_whats_new_preference_round_trips_with_the_dialog_checkbox() {
  SettingsValueRestorer restore_never(kNeverShowKey);
  SettingsValueRestorer restore_version(kLastRunVersionKey);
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
  // A start of this version in a profile an older one recorded: the upgrade dialog is due.
  const auto start_after_upgrade = [&](const std::function<void(QCheckBox&)>& with_never) {
    auto settings = patchy::ui::app_settings();
    settings.setValue(kLastRunVersionKey, QStringLiteral("1.40"));
    settings.sync();
    return view_notes_dialog(
        [&] { patchy::ui::show_upgrade_notes_if_due(window, settings, QStringLiteral(PATCHY_VERSION), true); },
        [&](QDialog&, QCheckBox* never) {
          CHECK(never != nullptr);
          with_never(*never);
        });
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
  // Off: an upgrade starts without the dialog.
  CHECK(!start_after_upgrade([](QCheckBox&) {}).opened);

  // Ticking the box and pressing OK brings the dialog back; Cancel discards a change.
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* check = find_check(dialog);
    CHECK(!check->isChecked());
    check->setChecked(true);  // Cancel discards it
  });
  CHECK(stored_never());
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) { find_check(dialog)->setChecked(true); });
  CHECK(!stored_never());
  CHECK(patchy::ui::release_notes_after_update_enabled(patchy::ui::app_settings()));

  // The dialog's opt-out box unticks the Preferences box, and the next upgrade is silent.
  auto view = start_after_upgrade([](QCheckBox& never) { never.click(); });
  CHECK(view.opened && view.has_never_box && !view.never_checked);
  CHECK(stored_never());
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) { CHECK(!find_check(dialog)->isChecked()); });
  CHECK(!start_after_upgrade([](QCheckBox&) {}).opened);
}

// GitHub issue 811, second follow-up: the opt-out box belongs to the dialog Patchy opens by
// itself after an upgrade. The same notes opened from Help > What's New have no such box.
// local-083: the box names future updates, and a muted line above it says the notes show
// once, so it does not read as "hide these notes".
void ui_whats_new_never_show_again_is_only_in_the_upgrade_dialog() {
  SettingsValueRestorer restore_never(kNeverShowKey);
  SettingsValueRestorer restore_version(kLastRunVersionKey);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(kNeverShowKey);
    settings.setValue(kLastRunVersionKey, QStringLiteral("1.40"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  QStringList upgrade_boxes;
  QString upgrade_once_line;
  auto settings = patchy::ui::app_settings();
  const auto upgrade = view_notes_dialog(
      [&] { patchy::ui::show_upgrade_notes_if_due(window, settings, QStringLiteral(PATCHY_VERSION), true); },
      [&](QDialog& dialog, QCheckBox*) {
        for (const auto* box : dialog.findChildren<QCheckBox*>()) {
          upgrade_boxes.push_back(box->text());
        }
        if (const auto* once = dialog.findChild<QLabel*>(QStringLiteral("postUpgradeNotesOnceLabel"))) {
          upgrade_once_line = once->text();
        }
        (void)capture_widget_artifact("issue811_upgrade_dialog_has_never_show_again", dialog);
      });
  CHECK(upgrade.opened);
  CHECK(upgrade.has_never_box);
  CHECK(upgrade_boxes == QStringList{QStringLiteral("Don't show What's New after future updates")});
  CHECK(upgrade_once_line ==
        QStringLiteral("These notes show once after each update. Help > What's New opens them at any time."));

  bool help_has_any_box = true;
  bool help_has_once_line = true;
  const auto help = view_notes_dialog([&] { require_action(window, "helpWhatsNewAction")->trigger(); },
                                      [&](QDialog& dialog, QCheckBox*) {
                                        help_has_any_box = !dialog.findChildren<QCheckBox*>().isEmpty();
                                        help_has_once_line =
                                            dialog.findChild<QLabel*>(QStringLiteral("postUpgradeNotesOnceLabel")) !=
                                            nullptr;
                                        (void)capture_widget_artifact("issue811_help_dialog_has_no_checkbox", dialog);
                                      });
  CHECK(help.opened);
  CHECK(!help.has_never_box);
  CHECK(!help_has_any_box);
  CHECK(!help_has_once_line);
  // Both list release notes, and neither changed the setting.
  CHECK(!upgrade.versions.isEmpty() && !help.versions.isEmpty());
  CHECK(!patchy::ui::app_settings().contains(kNeverShowKey));
}

// Records the owner window's state at the moment the What's New dialog gets its Show event.
class NotesDialogShowProbe final : public QObject {
public:
  explicit NotesDialogShowProbe(QWidget& owner) : owner_(owner) { qApp->installEventFilter(this); }

  std::optional<QRect> owner_geometry_at_show;
  bool owner_exposed_at_show{false};

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Show && !owner_geometry_at_show.has_value() &&
        watched->objectName() == QStringLiteral("postUpgradeNotesDialog")) {
      owner_geometry_at_show = owner_.geometry();
      owner_exposed_at_show = owner_.windowHandle() != nullptr && owner_.windowHandle()->isExposed();
    }
    return false;
  }

private:
  QWidget& owner_;
};

// GitHub issue 811, second follow-up: startup opens What's New right after the main window's
// first show(), before the window system has placed that window, and on KDE the dialog landed
// off to one side of the maximized window. The dialog now opens only once its owner has
// settled, centered on the owner's final frame. Two startups: the maximize requested before
// show() (X11: the size arrives some turns later) and one turn after it (MainWindow on Wayland).
void ui_post_upgrade_notes_open_after_the_window_settles() {
  QTemporaryDir profile;
  CHECK(profile.isValid());
  for (const bool maximize_after_show : {false, true}) {
    QSettings settings(profile.filePath(maximize_after_show ? QStringLiteral("after.ini") : QStringLiteral("before.ini")),
                       QSettings::IniFormat);
    settings.setValue(kLastRunVersionKey, QStringLiteral("1.50"));
    QWidget owner;
    owner.setObjectName(QStringLiteral("notesOwnerWindow"));
    // A restored normal frame low and to the right, as a window left there before it was maximized.
    const QRect normal(420, 380, 260, 200);
    owner.setGeometry(normal);
    if (maximize_after_show) {
      owner.show();
      QTimer::singleShot(0, &owner, [&owner] { owner.showMaximized(); });
    } else {
      owner.showMaximized();
    }
    // No event has run since show(): this is where main() asks for the dialog.
    NotesDialogShowProbe probe(owner);
    QRect dialog_frame;
    QRect owner_frame;
    const auto view = view_notes_dialog(
        [&] { patchy::ui::show_upgrade_notes_if_due(owner, settings, QStringLiteral("1.51"), true); },
        [&](QDialog& dialog, QCheckBox*) {
          process_events_for(30);  // the placement recheck that follows Show
          dialog_frame = dialog.frameGeometry();
          owner_frame = owner.frameGeometry();
          CHECK(dialog.parentWidget() == &owner);
          CHECK(dialog.windowHandle() != nullptr && dialog.windowHandle()->transientParent() == owner.windowHandle());
        });
    CHECK(view.opened);
    CHECK(view.versions == QStringList{QStringLiteral("1.51")});
    // The owner had its final, maximized frame and was on screen when the dialog showed.
    const QRect available = owner.screen()->availableGeometry();
    CHECK(probe.owner_geometry_at_show.has_value());
    CHECK(probe.owner_exposed_at_show);
    CHECK(owner.isMaximized());
    CHECK(owner.geometry().size() != normal.size());
    CHECK(owner.geometry().width() * 10 >= available.width() * 9);
    CHECK(probe.owner_geometry_at_show.value_or(QRect()) == owner.geometry());
    // Centered on it.
    CHECK(owner_frame == owner.frameGeometry());
    CHECK((dialog_frame.center() - owner_frame.center()).manhattanLength() <= 2);
  }

  // The wait itself: nothing for a window that is not showing, the quiet time for one that
  // is, the limit for one that never rests, and false for one closed meanwhile.
  QElapsedTimer timer;
  QWidget hidden;
  timer.start();
  CHECK(!patchy::ui::wait_for_window_to_settle(hidden));
  CHECK(timer.elapsed() < patchy::ui::kWindowSettleQuietMs);

  QWidget resting;
  resting.setGeometry(100, 100, 240, 180);
  resting.show();
  timer.restart();
  CHECK(patchy::ui::wait_for_window_to_settle(resting));
  CHECK(timer.elapsed() >= patchy::ui::kWindowSettleQuietMs);
  CHECK(timer.elapsed() < patchy::ui::kWindowSettleLimitMs);

  QTimer mover;
  int step = 0;
  QObject::connect(&mover, &QTimer::timeout, &resting, [&] { resting.move(100 + (++step % 2) * 20, 100); });
  mover.start(20);
  timer.restart();
  CHECK(patchy::ui::wait_for_window_to_settle(resting, /*limit_ms=*/300));
  CHECK(timer.elapsed() >= 300);
  mover.stop();

  QTimer::singleShot(20, &resting, [&resting] { resting.close(); });
  CHECK(!patchy::ui::wait_for_window_to_settle(resting));
}

}  // namespace

std::vector<patchy::test::TestCase> post_upgrade_notes_tests() {
  return {{"ui_post_upgrade_notes_record_and_display_offline", ui_post_upgrade_notes_record_and_display_offline},
          {"ui_post_upgrade_notes_old_profile_shows_the_running_version_once",
           ui_post_upgrade_notes_old_profile_shows_the_running_version_once},
          {"ui_help_whats_new_opens_the_notes_dialog", ui_help_whats_new_opens_the_notes_dialog},
          {"ui_whats_new_preference_round_trips_with_the_dialog_checkbox",
           ui_whats_new_preference_round_trips_with_the_dialog_checkbox},
          {"ui_whats_new_never_show_again_is_only_in_the_upgrade_dialog",
           ui_whats_new_never_show_again_is_only_in_the_upgrade_dialog},
          {"ui_post_upgrade_notes_open_after_the_window_settles", ui_post_upgrade_notes_open_after_the_window_settles}};
}
