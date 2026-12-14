#pragma once

#include <QDialog>
#include <QDialogButtonBox>
#include <QString>
#include <QTextBrowser>
#include <QVariant>

class QLocale;
class QSettings;

class QAbstractButton;
class QCheckBox;
class QLabel;
class QPushButton;

namespace patchy::ui {

struct ReleaseNotesResult;

// The gap below each list item in the "What's New" box, as a fraction of the box's line spacing.
inline constexpr double kReleaseNotesListItemGap = 0.5;

// The "What's New" box: a read-only QTextBrowser that loads no resources at all, so nothing in
// the downloaded notes can make it read a file or contact a server (an image or a style sheet
// it names shows as nothing).
class ReleaseNotesBrowser : public QTextBrowser {
public:
  explicit ReleaseNotesBrowser(QWidget* parent = nullptr);
  void show_notes(const ReleaseNotesResult& result);
  QVariant loadResource(int type, const QUrl& name) override;
};

// The What's New dialog after an upgrade (docs/auto-update-upgrade-notes.md). Records
// `running_version` in updates/lastRunVersion, then:
// - a recorded older version: shows every bundled release crossed, newest first;
// - no record and `profile_existed` (the profile held settings before this run wrote any, so a
//   Patchy from before the record existed ran there): shows the running version's notes once;
// - no record in a new profile: nothing.
// Nothing is shown while "Show What's New after an update" is off. When `parent`'s window is
// showing, the dialog opens once that window has settled (wait_for_window_to_settle), so it
// centers on the window's final frame; the wait pumps events with user input left queued.
void show_upgrade_notes_if_due(QWidget& parent, QSettings& settings, const QString& running_version,
                               bool profile_existed);

// Help > What's New: the same notes at any time, with the running version and the releases
// before it (kReleaseNotesMaxVersions in all), whatever the setting says. No opt-out
// box here: Preferences holds that setting.
void show_whats_new(QWidget& parent, QSettings& settings, const QString& running_version);

// "Show What's New after an update" (Preferences) and the "Don't show What's New after
// future updates" box of the dialog after an upgrade are one setting: the permanent key
// updates/neverShowReleaseNotes, stored inverted.
[[nodiscard]] bool release_notes_after_update_enabled(const QSettings& settings);
void set_release_notes_after_update_enabled(QSettings& settings, bool enabled);

// The Update Available prompt (MainWindow::show_update_available; docs/auto-update.md): the
// update sentence, a read-only "What's New" box with the release notes of every version
// between the running one and the new one (GitHub issue 794), an "All release notes" link,
// the "Don't ask again" checkbox and the answer buttons. It keeps QMessageBox's object
// name and the calls its callers and tests used (text, defaultButton, clickedButton).
// The notes arrive after it opens (set_release_notes); it never waits for them.
class UpdateAvailableDialog : public QDialog {
  Q_OBJECT

public:
  UpdateAvailableDialog(const QString& text, const QString& skip_version_text, QWidget* parent = nullptr);

  // Adds an answer button. Any button closes the dialog; RejectRole rejects, the rest accept.
  QPushButton* addButton(const QString& text, QDialogButtonBox::ButtonRole role);
  void setDefaultButton(QPushButton* button);
  [[nodiscard]] QPushButton* defaultButton() const;
  // The button that closed the dialog; null after Esc or the window's close button.
  [[nodiscard]] QAbstractButton* clickedButton() const { return clicked_button_; }
  [[nodiscard]] QString text() const;
  [[nodiscard]] QCheckBox* checkBox() const { return skip_check_; }
  [[nodiscard]] QTextBrowser* release_notes_browser() const { return notes_; }

  // Shows the fetched notes, or "could not be loaded" when result.loaded is false.
  void set_release_notes(const ReleaseNotesResult& result);

private:
  QLabel* text_label_{nullptr};
  ReleaseNotesBrowser* notes_{nullptr};
  QCheckBox* skip_check_{nullptr};
  QDialogButtonBox* buttons_{nullptr};
  QPushButton* default_button_{nullptr};
  QAbstractButton* clicked_button_{nullptr};
};

// The Markdown the "What's New" box shows for `result` (headings "Version 1.49 - December 8,
// 2026", the date in `locale`, newest first), exposed for tests. Empty when result.loaded is
// false.
[[nodiscard]] QString release_notes_markdown(const ReleaseNotesResult& result, const QLocale& locale);

}  // namespace patchy::ui
