#include "ui/update_available_dialog.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QCheckBox>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTimer>

namespace {

using namespace patchy::test::ui;

void ui_post_upgrade_notes_record_and_display_offline() {
  QTemporaryDir profile;
  CHECK(profile.isValid());
  const auto path = profile.filePath(QStringLiteral("Patchy.ini"));
  const auto last = QStringLiteral("updates/lastRunVersion");
  QWidget parent;

  // Each launch reopens the same on-disk profile. Collect only release headings.
  const auto launch = [&](const QString& version, bool opt_out = false) {
    QSettings settings(path, QSettings::IniFormat);
    QStringList versions;
    QObject scope;
    QTimer::singleShot(0, &scope, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("postUpgradeNotesDialog"));
      CHECK(dialog != nullptr);
      auto close = qScopeGuard([dialog] { dialog->reject(); });
      auto* notes = dialog->findChild<QTextBrowser*>();
      CHECK(notes != nullptr);
      for (auto block = notes->document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel() == 3 && block.text().startsWith(QStringLiteral("Version "))) {
          versions.push_back(block.text().section(QLatin1Char(' '), 1, 1));
        }
      }
      if (version == QStringLiteral("1.50")) {
        save_widget_artifact("post_upgrade_notes", *dialog);
      }
      auto* never = dialog->findChild<QCheckBox*>();
      CHECK(never != nullptr && !never->isChecked());
      if (opt_out) {
        never->click();
      }
    }));
    patchy::ui::show_upgrade_notes_if_due(parent, settings, version);
    return versions;
  };
  CHECK(launch(QStringLiteral("1.48")).isEmpty());
  CHECK(QSettings(path, QSettings::IniFormat).value(last).toString() == QStringLiteral("1.48"));
  {
    QSettings existing(path, QSettings::IniFormat);
    existing.remove(last);
    existing.setValue(QStringLiteral("updates/checkOnStartup"), false);
  }
  CHECK(launch(QStringLiteral("1.34")).isEmpty());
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
  CHECK(QSettings(path, QSettings::IniFormat).value(last).toString() == QStringLiteral("1.50"));
  CHECK(launch(QStringLiteral("1.51")).isEmpty());
  CHECK(QSettings(path, QSettings::IniFormat).value(last).toString() == QStringLiteral("1.51"));
}

}  // namespace

std::vector<patchy::test::TestCase> post_upgrade_notes_tests() {
  return {{"ui_post_upgrade_notes_record_and_display_offline", ui_post_upgrade_notes_record_and_display_offline}};
}
