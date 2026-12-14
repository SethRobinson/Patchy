// The Update Available prompt with its release notes (update_available_dialog.hpp;
// docs/auto-update.md, "Release notes").

#include "ui/update_available_dialog.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/localization.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"
#include "ui/update_checker.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QFile>
#include <QFontMetricsF>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QSizeGrip>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBrowser>
#include <QTextList>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

int qInitResources_release_history();

namespace patchy::ui {

namespace {

// QTextDocument's Markdown import colors links with the palette's default blue, unreadable
// on the dark themes; repaint them in the theme's link color.
void recolor_note_links(QTextDocument& document) {
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      if (!fragment.isValid() || !fragment.charFormat().isAnchor()) {
        continue;
      }
      QTextCursor cursor(&document);
      cursor.setPosition(fragment.position());
      cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
      QTextCharFormat format;
      format.setForeground(theme().link_text);
      cursor.mergeCharFormat(format);
    }
  }
}

// Links open in the browser, never inside the box. Relative ones (a docs/ page) resolve
// against the repository on GitHub; anything but http(s) is ignored.
void open_note_link(const QUrl& link) {
  const auto url = link.isRelative() ? QUrl(QString::fromLatin1(kReleaseNotesLinkBaseUrl)).resolved(link) : link;
  if (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http")) {
    QDesktopServices::openUrl(url);
  }
}

// Markdown headings get almost no space above them, so the versions ran together; give
// every version heading after the first a gap.
void space_version_headings(QTextDocument& document) {
  bool first = true;
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    if (block.blockFormat().headingLevel() == 0) {
      continue;
    }
    if (!first) {
      QTextCursor cursor(block);
      auto format = block.blockFormat();
      format.setTopMargin(std::max(format.topMargin(), 14.0));
      cursor.setBlockFormat(format);
    }
    first = false;
  }
}

// Markdown list items sit flush against each other, so a long list of notes reads as one
// block; give each item about half a line below it. The lines of a wrapped item keep their
// normal spacing, and the gap scales with the box's font.
void space_list_items(QTextDocument& document) {
  const qreal gap = std::round(QFontMetricsF(document.defaultFont()).lineSpacing() * kReleaseNotesListItemGap);
  for (QTextBlock block = document.begin(); block != document.end(); block = block.next()) {
    if (block.textList() == nullptr) {
      continue;
    }
    QTextCursor cursor(block);
    auto format = block.blockFormat();
    format.setBottomMargin(std::max(format.bottomMargin(), gap));
    cursor.setBlockFormat(format);
  }
}

void add_all_notes_link(QVBoxLayout& layout) {
  auto* all_notes = new QLabel(layout.parentWidget());
  all_notes->setObjectName(QStringLiteral("updateAllReleaseNotesLink"));
  all_notes->setTextFormat(Qt::RichText);
  all_notes->setTextInteractionFlags(Qt::TextBrowserInteraction);
  all_notes->setOpenExternalLinks(true);
  set_themed_label_text(*all_notes, QStringLiteral("<a style=\"color:@link_text\" href=\"%1\">%2</a>")
                                        .arg(QString::fromLatin1(kAllReleaseNotesUrl),
                                             UpdateAvailableDialog::tr("All release notes").toHtmlEscaped()));
  layout.addWidget(all_notes);
}

}  // namespace

ReleaseNotesBrowser::ReleaseNotesBrowser(QWidget* parent) : QTextBrowser(parent) {
  setObjectName(QStringLiteral("updateReleaseNotesBrowser"));
  setOpenLinks(false);
  setOpenExternalLinks(false);
  document()->setDocumentMargin(10);
  connect(this, &QTextBrowser::anchorClicked, this, open_note_link);
}

QVariant ReleaseNotesBrowser::loadResource(int type, const QUrl& name) {
  // Images and style sheets named by the notes are never fetched: a file:// or UNC (\\server) path
  // read from the notes must not reach the disk or a network server (AGENTS.md). Links are not
  // resources; they open in the browser through anchorClicked.
  (void)type;
  (void)name;
  return {};
}

QString release_notes_markdown(const ReleaseNotesResult& result, const QLocale& locale) {
  if (!result.loaded) {
    return {};
  }
  QStringList parts;
  for (const auto& section : result.selection.sections) {
    const auto date = release_notes_date_text(section.date, locale);
    const auto heading = date.isEmpty() ? UpdateAvailableDialog::tr("Version %1").arg(section.version)
                                        : UpdateAvailableDialog::tr("Version %1 - %2").arg(section.version, date);
    parts.push_back(QStringLiteral("### ") + heading);
    parts.push_back(section.markdown);
  }
  if (result.selection.more_versions) {
    parts.push_back(UpdateAvailableDialog::tr("Older versions are in the full release notes."));
  }
  return parts.join(QStringLiteral("\n\n"));
}

UpdateAvailableDialog::UpdateAvailableDialog(const QString& text, const QString& skip_version_text, QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("updateAvailableMessageBox"));
  setWindowTitle(tr("Update Available"));
  setSizeGripEnabled(true);
  mark_dialog_always_centered(*this);

  auto* layout = new QVBoxLayout(this);
  text_label_ = new QLabel(text, this);
  text_label_->setObjectName(QStringLiteral("updateAvailableText"));
  text_label_->setTextFormat(Qt::PlainText);
  text_label_->setWordWrap(true);
  text_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(text_label_);

  auto* heading = new QLabel(tr("What's New"), this);
  heading->setObjectName(QStringLiteral("updateReleaseNotesHeading"));
  auto heading_font = heading->font();
  heading_font.setBold(true);
  heading->setFont(heading_font);
  layout->addSpacing(6);
  layout->addWidget(heading);

  notes_ = new ReleaseNotesBrowser(this);
  notes_->setPlainText(tr("Loading release notes..."));
  layout->addWidget(notes_, 1);
  add_all_notes_link(*layout);

  skip_check_ = new QCheckBox(skip_version_text, this);
  skip_check_->setObjectName(QStringLiteral("updateSkipVersionCheck"));
  layout->addWidget(skip_check_);

  buttons_ = new QDialogButtonBox(this);
  buttons_->setObjectName(QStringLiteral("updateAvailableButtons"));
  connect(buttons_, &QDialogButtonBox::clicked, this, [this](QAbstractButton* button) {
    clicked_button_ = button;
    done(buttons_->buttonRole(button) == QDialogButtonBox::RejectRole ? QDialog::Rejected : QDialog::Accepted);
  });
  // QDialog's size grip sits over the bottom-right corner (Windows, Linux; macOS hides it):
  // keep the last button clear of it.
  if (const auto* grip = findChild<QSizeGrip*>(); grip != nullptr && !grip->isHidden()) {
    buttons_->setContentsMargins(0, 0, grip->sizeHint().width(), 0);
  }
  layout->addWidget(buttons_);

  resize(560, 480);
}

QPushButton* UpdateAvailableDialog::addButton(const QString& text, QDialogButtonBox::ButtonRole role) {
  auto* button = buttons_->addButton(text, role);
  button->setAutoDefault(false);
  return button;
}

void UpdateAvailableDialog::setDefaultButton(QPushButton* button) {
  if (default_button_ != nullptr) {
    default_button_->setDefault(false);
  }
  default_button_ = button;
  if (button != nullptr) {
    button->setDefault(true);
    button->setFocus();
  }
}

QPushButton* UpdateAvailableDialog::defaultButton() const {
  return default_button_;
}

QString UpdateAvailableDialog::text() const {
  return text_label_->text();
}

void UpdateAvailableDialog::set_release_notes(const ReleaseNotesResult& result) {
  if (!result.loaded) {
    notes_->setPlainText(tr("Release notes could not be loaded."));
    return;
  }
  notes_->show_notes(result);
}

void ReleaseNotesBrowser::show_notes(const ReleaseNotesResult& result) {
  // GitHub's dialect without raw HTML: the notes are Markdown text, never markup that could
  // ask the box for a resource (ReleaseNotesBrowser loads none anyway).
  const QLocale ui_locale(LocalizationManager::instance().current_language());
  document()->setMarkdown(release_notes_markdown(result, ui_locale),
                          QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
                                                          QTextDocument::MarkdownNoHTML));
  recolor_note_links(*document());
  space_version_headings(*document());
  space_list_items(*document());
  moveCursor(QTextCursor::Start);
}

namespace {

// Permanent settings keys (AGENTS.md, persisted identifiers).
QString last_run_version_key() { return QStringLiteral("updates/lastRunVersion"); }
QString never_show_release_notes_key() { return QStringLiteral("updates/neverShowReleaseNotes"); }

// The notes built into the executable (the build's README entry and RELEASE-HISTORY.md) in
// the UI language; empty when the resource cannot be read.
std::vector<ReleaseNotesSection> bundled_release_notes() {
  static const int registered = ::qInitResources_release_history();
  (void)registered;
  QFile file(QStringLiteral(":/patchy/update_info.json"));
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return parse_update_info(file.readAll(), LocalizationManager::instance().current_language());
}

// `running_version` and the releases before it, newest first, at most `count` of them. Every
// release is newer than version 0, so the selection starts at the oldest bundled one.
ReleaseNotesSelection releases_through(const std::vector<ReleaseNotesSection>& sections,
                                       const QString& running_version, int count) {
  return select_release_notes(sections, QStringLiteral("0"), running_version, count);
}

// Who opens the offline What's New dialog: the first start after an upgrade, or Help > What's New.
enum class ReleaseNotesOpening { AfterUpgrade, FromHelp };

// The offline What's New dialog. After an upgrade it has a "Don't show What's New after
// future updates" box under a muted "These notes show once" line; the box shows
// the stored choice and writes it at once, so it and the Preferences checkbox always agree.
// Opened from Help it has none: the user asked for the notes, and Preferences holds the setting.
void exec_release_notes_dialog(QWidget& parent, QSettings& settings, ReleaseNotesSelection selection,
                               ReleaseNotesOpening opening) {
  // Its parent is the main window (or a window of it), so the dialog is that window's
  // transient child: a Wayland compositor, which alone places windows there, centers it on
  // the parent.
  QDialog dialog(&parent);
  dialog.setObjectName(QStringLiteral("postUpgradeNotesDialog"));
  dialog.setWindowTitle(UpdateAvailableDialog::tr("What's New"));
  mark_dialog_always_centered(dialog);
  auto* layout = new QVBoxLayout(&dialog);
  auto* notes = new ReleaseNotesBrowser(&dialog);
  if (selection.sections.empty()) {
    notes->setPlainText(UpdateAvailableDialog::tr("Release notes could not be loaded."));
  } else {
    notes->show_notes({true, std::move(selection)});
  }
  layout->addWidget(notes, 1);
  add_all_notes_link(*layout);
  if (opening == ReleaseNotesOpening::AfterUpgrade) {
    // The box turns off the dialog for every later upgrade, not just these notes (local-083):
    // the line above it says the notes show once anyway, and the box's text names the future.
    auto* once = new QLabel(UpdateAvailableDialog::tr("These notes show once after each update. "
                                                      "Help > What's New opens them at any time."),
                            &dialog);
    once->setObjectName(QStringLiteral("postUpgradeNotesOnceLabel"));
    once->setWordWrap(true);
    set_themed_style(*once, QStringLiteral("color: @hint_text;"));
    layout->addWidget(once);
    auto* never = new QCheckBox(UpdateAvailableDialog::tr("Don't show What's New after future updates"), &dialog);
    never->setObjectName(QStringLiteral("postUpgradeNotesNeverCheck"));
    never->setChecked(!release_notes_after_update_enabled(settings));
    layout->addWidget(never);
    QObject::connect(never, &QCheckBox::toggled, &dialog, [&settings](bool checked) {
      set_release_notes_after_update_enabled(settings, !checked);
      settings.sync();
    });
  }
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.resize(560, 480);
  exec_dialog(dialog);
}

}  // namespace

bool release_notes_after_update_enabled(const QSettings& settings) {
  return !settings.value(never_show_release_notes_key(), false).toBool();
}

void set_release_notes_after_update_enabled(QSettings& settings, bool enabled) {
  settings.setValue(never_show_release_notes_key(), !enabled);
}

void show_upgrade_notes_if_due(QWidget& parent, QSettings& settings, const QString& running_version,
                               bool profile_existed) {
  const auto previous = settings.value(last_run_version_key()).toString();
  if (previous == running_version || update_version_is_newer(previous, running_version)) {
    return;
  }
  // Remember the highest observed version before entering the dialog's event loop.
  settings.setValue(last_run_version_key(), running_version);
  settings.sync();
  const bool upgraded = update_version_is_newer(running_version, previous);
  // Patchy 1.51 and earlier kept no version record. A profile that held settings before this
  // run and has no record was left by such a copy: show this version's notes once. A new
  // profile has nothing to compare and starts silently.
  const bool from_unrecorded_copy = previous.isEmpty() && profile_existed;
  if ((!upgraded && !from_unrecorded_copy) || !release_notes_after_update_enabled(settings)) {
    return;
  }
  const auto sections = bundled_release_notes();
  auto selection = upgraded ? select_release_notes(sections, previous, running_version, static_cast<int>(sections.size()))
                            : releases_through(sections, running_version, 1);
  if (selection.sections.empty()) {
    return;
  }
  // Startup calls this right after the main window's first show(), before the window system
  // has placed the window: wait for its final frame so the dialog centers on it (GitHub issue
  // 811, a maximized window on KDE). Nothing to show to a window closed meanwhile.
  if (parent.window()->isVisible() && !wait_for_window_to_settle(parent)) {
    return;
  }
  exec_release_notes_dialog(parent, settings, std::move(selection), ReleaseNotesOpening::AfterUpgrade);
}

void show_whats_new(QWidget& parent, QSettings& settings, const QString& running_version) {
  exec_release_notes_dialog(parent, settings,
                            releases_through(bundled_release_notes(), running_version, kReleaseNotesMaxVersions),
                            ReleaseNotesOpening::FromHelp);
}

}  // namespace patchy::ui
